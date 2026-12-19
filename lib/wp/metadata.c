/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author Raghavendra Rao <raghavendra.rao@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "metadata.h"
#include "core.h"
#include "log.h"
#include "error.h"
#include "wpenums.h"
#include "private/context.h"
#include "private/proxy.h"

#include <errno.h>
#include <pipewire/impl.h>
#include <pipewire/pipewire.h>
#include <spa/utils/result.h>
#include <pipewire/extensions/metadata.h>

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-metadata")

/*! \defgroup wpmetadata WpMetadata */
/*!
 * \struct WpMetadata
 *
 * The WpMetadata class allows accessing the properties and methods of
 * PipeWire metadata object (`struct pw_metadata`).
 *
 * A WpMetadata is constructed internally when a new metadata object appears on the
 * PipeWire registry and it is made available through the WpObjectManager API.
 *
 * \gsignals
 *
 * \par changed
 * \parblock
 * \code
 * void
 * changed_callback (WpMetadata * self,
 *                   guint subject,
 *                   gchar * key,
 *                   gchar * type,
 *                   gchar * value,
 *                   gpointer user_data)
 * \endcode
 * Emitted when metadata change
 *
 * Parameters:
 * - `subject` - the metadata subject id
 * - `key` - the metadata key
 * - `type` - the value type
 * - `value` - the metadata value
 *
 * Flags: G_SIGNAL_RUN_LAST
 * \endparblock
 */
enum {
  SIGNAL_CHANGED,
  N_SIGNALS,
};

static guint32 signals[N_SIGNALS] = {0};

/* data structure */

struct item
{
  uint32_t subject;
  gchar *key;
  gchar *type;
  gchar *value;
};

static void
set_item (struct item * item, uint32_t subject, const char * key,
    const char * type, const char * value)
{
  item->subject = subject;
  item->key = g_strdup (key);
  item->type = g_strdup (type);
  item->value = g_strdup (value);
}

static void
clear_item (struct item * item)
{
  g_free (item->key);
  g_free (item->type);
  g_free (item->value);
  spa_zero (*item);
}

static struct item *
find_item (struct pw_array * metadata, uint32_t subject, const char * key)
{
  struct item *item;

  pw_array_for_each (item, metadata) {
    if (item->subject == subject && (key == NULL || !strcmp (item->key, key))) {
      return item;
    }
  }
  return NULL;
}

static int
clear_subject (struct pw_array * metadata, uint32_t subject)
{
  struct item *item;
  uint32_t removed = 0;

  while (true) {
    item = find_item (metadata, subject, NULL);
    if (item == NULL)
      break;
    clear_item (item);
    pw_array_remove (metadata, item);
    removed++;
  }

  return removed;
}

static void
clear_items (struct pw_array * metadata)
{
  struct item *item;

  pw_array_consume (item, metadata) {
    clear_item (item);
    pw_array_remove (metadata, item);
  }
  pw_array_reset (metadata);
}

struct _WpMetadata
{
  WpGlobalProxy parent;

  struct pw_metadata *iface;
  struct spa_hook listener;
  struct pw_array metadata;
  gboolean listener_added;
  GQueue pending_changes;
};

G_DEFINE_TYPE (WpMetadata, wp_metadata, WP_TYPE_GLOBAL_PROXY)

/* a change waiting to come back from PipeWire; the changes are completed in
   the order they are made, so that a callback also means that all the earlier
   changes are stored */
typedef struct _PendingChange PendingChange;
struct _PendingChange
{
  WpMetadata *metadata;
  guint32 subject;  /* PW_ID_ANY for wp_metadata_clear() */
  gchar *key;
  gchar *value;
  gint seq;         /* the seq of the request, which its error carries */
  gboolean stored;
  GTask *task;
  GClosure *closure;
};

static PendingChange *
pending_change_new (WpMetadata * self, guint32 subject, const gchar * key,
    const gchar * value, GCancellable * cancellable, GClosure * closure)
{
  PendingChange *pc = g_slice_new0 (PendingChange);

  pc->metadata = self;
  pc->subject = subject;
  pc->key = g_strdup (key);
  pc->value = g_strdup (value);
  g_closure_sink (g_closure_ref (closure));
  if (G_CLOSURE_NEEDS_MARSHAL (closure))
    g_closure_set_marshal (closure, g_cclosure_marshal_VOID__OBJECT);
  pc->task = g_task_new (self, cancellable, NULL, NULL);
  pc->closure = closure;
  return pc;
}

static void
pending_change_free (PendingChange * pc)
{
  g_clear_pointer (&pc->closure, g_closure_unref);
  g_clear_object (&pc->task);
  g_clear_pointer (&pc->key, g_free);
  g_clear_pointer (&pc->value, g_free);
  g_slice_free (PendingChange, pc);
}

static void
complete_pending_change (PendingChange * pc, GError * error)
{
  GValue values[2] = { G_VALUE_INIT, G_VALUE_INIT };

  if (error)
    g_task_return_error (pc->task, error);
  else
    g_task_return_boolean (pc->task, TRUE);

  /* the task has no callback, so the closure is invoked right away */
  g_value_init (&values[0], G_TYPE_OBJECT);
  g_value_init (&values[1], G_TYPE_OBJECT);
  g_value_set_object (&values[0], pc->metadata);
  g_value_set_object (&values[1], pc->task);
  g_closure_invoke (pc->closure, NULL, 2, values, NULL);
  g_value_unset (&values[0]);
  g_value_unset (&values[1]);

  pending_change_free (pc);
}

static gboolean
has_subject (WpMetadata * self, guint32 subject)
{
  g_autoptr (WpIterator) it = wp_metadata_new_iterator (self, subject);
  g_auto (GValue) item = G_VALUE_INIT;
  return wp_iterator_next (it, &item);
}

static void
complete_stored_changes (WpMetadata * self)
{
  PendingChange *pc;

  /* clearing is also done if there is nothing left to clear, as PipeWire then
     sends no change */
  while ((pc = g_queue_peek_head (&self->pending_changes)) &&
      (pc->stored || (!pc->key && !has_subject (self, pc->subject)))) {
    g_queue_remove (&self->pending_changes, pc);
    complete_pending_change (pc, NULL);
  }
}

/* marks the change that this event stores */
static void
check_pending_changes_for_event (WpMetadata * self, guint32 subject,
    const gchar * key, const gchar * value)
{
  for (GList *l = self->pending_changes.head; l; l = l->next) {
    PendingChange *pc = l->data;
    if (pc->stored)
      continue;
    if (key) {
      if (pc->subject == subject && !g_strcmp0 (pc->key, key) &&
          !g_strcmp0 (pc->value, value)) {
        pc->stored = TRUE;
        break;
      }
    } else {
      /* clearing a subject unsets each of its keys */
      if (pc->subject == subject && !pc->value)
        pc->stored = TRUE;
    }
  }
  complete_stored_changes (self);
}

/* a change that PipeWire refuses never comes back, so it fails with the
   error of its request */
static void
wp_metadata_error (WpProxy * proxy, gint seq, gint res, const gchar * message)
{
  WpMetadata *self = WP_METADATA (proxy);

  for (GList *l = self->pending_changes.head; l; l = l->next) {
    PendingChange *pc = l->data;
    if (pc->seq == seq) {
      g_queue_remove (&self->pending_changes, pc);
      complete_pending_change (pc, g_error_new (G_IO_ERROR,
          g_io_error_from_errno (-res), "%s", message));
      break;
    }
  }
  complete_stored_changes (self);
}

/* whether key has value once the earlier changes are applied */
static gboolean
expect_stored (WpMetadata * self, guint32 subject, const gchar * key,
    const gchar * type, const gchar * value)
{
  const gchar *t = NULL;
  const gchar *v = wp_metadata_find (self, subject, key, &t);
  gboolean same_type = !value || !type || !g_strcmp0 (t, type);

  for (GList *l = self->pending_changes.head; l; l = l->next) {
    PendingChange *other = l->data;
    if (other->subject == PW_ID_ANY ||
        (other->subject == subject && !other->key)) {
      v = NULL;
      same_type = TRUE;
    } else if (other->subject == subject && !g_strcmp0 (other->key, key)) {
      v = other->value;
      same_type = TRUE;
    }
  }
  return !g_strcmp0 (v, value) && same_type;
}

/* whether nothing is stored for subject, or at all for PW_ID_ANY, once the
   earlier changes are applied */
static gboolean
expect_empty (WpMetadata * self, guint32 subject)
{
  struct item *item;

  pw_array_for_each (item, &self->metadata) {
    if ((subject == PW_ID_ANY || item->subject == subject) &&
        !expect_stored (self, item->subject, item->key, NULL, NULL))
      return FALSE;
  }
  for (GList *l = self->pending_changes.head; l; l = l->next) {
    PendingChange *other = l->data;
    if (other->key && other->value &&
        (subject == PW_ID_ANY || other->subject == subject) &&
        !expect_stored (self, other->subject, other->key, NULL, NULL))
      return FALSE;
  }
  return TRUE;
}

/* adds a change, which is already stored if it changes nothing after the
   earlier changes, as PipeWire then sends no change */
static void
pending_change_add (WpMetadata * self, gint res, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value,
    GCancellable * cancellable, GClosure * closure)
{
  PendingChange *pc = pending_change_new (self, subject, key, value,
      cancellable, closure);

  /* a change that could not be sent fails right away */
  if (res < 0) {
    complete_pending_change (pc, g_error_new (G_IO_ERROR,
        g_io_error_from_errno (-res), "Failed to change the metadata: %s",
        spa_strerror (res)));
    return;
  }

  pc->seq = SPA_RESULT_ASYNC_SEQ (res);
  pc->stored = key ? expect_stored (self, subject, key, type, value) :
      expect_empty (self, subject);
  g_queue_push_tail (&self->pending_changes, pc);
  complete_stored_changes (self);
}

static void
wp_metadata_init (WpMetadata * self)
{
  pw_array_init (&self->metadata, 4096);
}

static void
wp_metadata_finalize (GObject * object)
{
  WpMetadata *self = WP_METADATA (object);

  g_warn_if_fail (g_queue_is_empty (&self->pending_changes));
  pw_array_clear (&self->metadata);

  G_OBJECT_CLASS (wp_metadata_parent_class)->finalize (object);
}

static WpObjectFeatures
wp_metadata_get_supported_features (WpObject * object)
{
  return WP_PROXY_FEATURE_BOUND | WP_METADATA_FEATURE_DATA;
}

enum {
  STEP_BIND = WP_TRANSITION_STEP_CUSTOM_START,
  STEP_CACHE
};

static guint
wp_metadata_activate_get_next_step (WpObject * object,
    WpFeatureActivationTransition * transition, guint step,
    WpObjectFeatures missing)
{
  g_return_val_if_fail (
      missing & (WP_PROXY_FEATURE_BOUND | WP_METADATA_FEATURE_DATA),
      WP_TRANSITION_STEP_ERROR);

  /* bind if not already bound */
  if (missing & WP_PROXY_FEATURE_BOUND)
    return STEP_BIND;
  else
    return STEP_CACHE;
}

static void
wp_metadata_activate_execute_step (WpObject * object,
    WpFeatureActivationTransition * transition, guint step,
    WpObjectFeatures missing)
{
  switch (step) {
  case STEP_CACHE:
    /* just wait for initial_sync_done() */
    break;
  case STEP_BIND:
    /* PipeWire never completes the bind on the exporting connection */
    wp_info_object (object, "binding; this completes only if the metadata is "
        "exported by another process or connection");
    G_GNUC_FALLTHROUGH;
  default:
    WP_OBJECT_CLASS (wp_metadata_parent_class)->
        activate_execute_step (object, transition, step, missing);
    break;
  }
}

static int
metadata_event_property (void *object, uint32_t subject, const char *key,
    const char *type, const char *value)
{
  WpMetadata *self = WP_METADATA (object);
  struct item *item = NULL;

  if (key == NULL) {
    if (clear_subject (&self->metadata, subject) > 0) {
      wp_debug_object (self, "remove id:%d", subject);
      g_signal_emit (self, signals[SIGNAL_CHANGED], 0, subject, NULL, NULL,
          NULL);
    }
    check_pending_changes_for_event (self, subject, NULL, NULL);
    return 0;
  }

  item = find_item (&self->metadata, subject, key);
  if (item == NULL) {
    if (value == NULL)
      return 0;
    item = pw_array_add (&self->metadata, sizeof (*item));
    if (item == NULL)
      return -errno;
  } else {
    clear_item (item);
  }

  if (value != NULL) {
    if (type == NULL)
      type = "string";
    set_item (item, subject, key, type, value);
    wp_debug_object (self, "add id:%d key:%s type:%s value:%s",
        subject, key, type, value);
  } else {
    type = NULL;
    pw_array_remove (&self->metadata, item);
    wp_debug_object (self, "remove id:%d key:%s", subject, key);
  }

  g_signal_emit (self, signals[SIGNAL_CHANGED], 0, subject, key, type, value);
  check_pending_changes_for_event (self, subject, key, value);
  return 0;
}

static const struct pw_metadata_events metadata_events = {
  PW_VERSION_METADATA_EVENTS,
  .property = metadata_event_property,
};

static void
initial_sync_done (WpConnection * connection, GAsyncResult * res, WpMetadata * self)
{
  g_autoptr (GError) error = NULL;

  if (wp_connection_sync_finish (connection, res, &error) < 0) {
    /* aborting can drop the last reference to self, but the closure from
       g_cclosure_new_object() keeps self alive until this function returns */
    wp_object_abort_activation (WP_OBJECT (self), g_steal_pointer (&error));
    return;
  }

  wp_object_update_features (WP_OBJECT (self), WP_METADATA_FEATURE_DATA, 0);
}

static void
wp_metadata_pw_proxy_created (WpProxy * proxy, struct pw_proxy * pw_proxy)
{
  WpMetadata *self = WP_METADATA (proxy);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));

  self->iface = (struct pw_metadata *) pw_proxy;

  /* Add listener */
  pw_metadata_add_listener (self->iface, &self->listener,
      &metadata_events, self);
  self->listener_added = TRUE;

  /* Sync to make sure all the initial values have arrived */
  wp_connection_sync_closure (wp_core_get_connection (core), NULL,
      g_cclosure_new_object ((GCallback) initial_sync_done, G_OBJECT (self)));
}

static void
wp_metadata_pw_proxy_destroyed (WpProxy * proxy)
{
  WpMetadata *self = WP_METADATA (proxy);
  PendingChange *pc;

  /* Remove listener and clear items */
  if (self->listener_added) {
    spa_hook_remove (&self->listener);
    self->listener_added = FALSE;
  }
  clear_items (&self->metadata);

  /* Remove DATA feature */
  wp_object_update_features (WP_OBJECT (self), 0, WP_METADATA_FEATURE_DATA);

  /* No change will come back anymore, so complete any pending changes */
  while ((pc = g_queue_peek_head (&self->pending_changes))) {
    g_queue_remove (&self->pending_changes, pc);
    complete_pending_change (pc, g_error_new (WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_OPERATION_FAILED, "The metadata proxy was destroyed"));
  }

  WP_PROXY_CLASS (wp_metadata_parent_class)->pw_proxy_destroyed (proxy);
}

static void
wp_metadata_class_init (WpMetadataClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpObjectClass *wpobject_class = (WpObjectClass *) klass;
  WpProxyClass *proxy_class = (WpProxyClass *) klass;

  object_class->finalize = wp_metadata_finalize;

  wpobject_class->get_supported_features = wp_metadata_get_supported_features;
  wpobject_class->activate_get_next_step = wp_metadata_activate_get_next_step;
  wpobject_class->activate_execute_step = wp_metadata_activate_execute_step;

  proxy_class->pw_iface_type = PW_TYPE_INTERFACE_Metadata;
  proxy_class->pw_iface_version = PW_VERSION_METADATA;
  proxy_class->pw_proxy_created = wp_metadata_pw_proxy_created;
  proxy_class->pw_proxy_destroyed = wp_metadata_pw_proxy_destroyed;
  proxy_class->error = wp_metadata_error;

  signals[SIGNAL_CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass),
      G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 4,
      G_TYPE_UINT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
}

/*!
 * \struct WpMetadataItem
 *
 * WpMetadataItem holds the subject, key, type and value of a metadata entry.
 */
struct _WpMetadataItem
{
  WpProxy *metadata;
  guint32 subject;
  const gchar *key;
  const gchar *type;
  const gchar *value;
};

G_DEFINE_BOXED_TYPE (WpMetadataItem, wp_metadata_item,
    wp_metadata_item_ref, wp_metadata_item_unref)

static WpMetadataItem *
wp_metadata_item_new (WpProxy *metadata, guint32 subject, const gchar *key,
    const gchar *type, const gchar *value)
{
  WpMetadataItem *self = g_rc_box_new0 (WpMetadataItem);
  self->metadata = g_object_ref (metadata);
  self->subject = subject;
  self->key = key;
  self->type = type;
  self->value = value;
  return self;
}

static void
wp_metadata_item_free (gpointer p)
{
  WpMetadataItem *self = p;
  g_clear_object (&self->metadata);
}

/*!
 * \brief Increases the reference count of a metadata item object
 * \ingroup wpmetadata
 * \param self a metadata item object
 * \returns (transfer full): \a self with an additional reference count on it
 * \since 0.5.0
 */
WpMetadataItem *
wp_metadata_item_ref (WpMetadataItem *self)
{
  return g_rc_box_acquire (self);
}

/*!
 * \brief Decreases the reference count on \a self and frees it when the ref
 * count reaches zero.
 * \ingroup wpmetadata
 * \param self (transfer full): a metadata item object
 * \since 0.5.0
 */
void
wp_metadata_item_unref (WpMetadataItem *self)
{
  g_rc_box_release_full (self, wp_metadata_item_free);
}

/*!
 * \brief Gets the subject from a metadata item
 *
 * \ingroup wpmetadata
 * \param self the item held by the GValue that was returned from the WpIterator
 *   of wp_metadata_new_iterator()
 * \returns the metadata subject of the \a item
 * \since 0.5.0
 */
guint32
wp_metadata_item_get_subject (WpMetadataItem * self)
{
  return self->subject;
}

/*!
 * \brief Gets the key from a metadata item
 *
 * \ingroup wpmetadata
 * \param self the item held by the GValue that was returned from the WpIterator
 *   of wp_metadata_new_iterator()
 * \returns (transfer none): the metadata key of the \a item
 * \since 0.5.0
 */
const gchar *
wp_metadata_item_get_key (WpMetadataItem * self)
{
  return self->key;
}

/*!
 * \brief Gets the value type from a metadata item
 *
 * \ingroup wpmetadata
 * \param self the item held by the GValue that was returned from the WpIterator
 *   of wp_metadata_new_iterator()
 * \returns (transfer none): the metadata value type of the \a item
 * \since 0.5.0
 */
const gchar *
wp_metadata_item_get_value_type (WpMetadataItem * self)
{
  return self->type;
}

/*!
 * \brief Gets the value from a metadata item
 *
 * \ingroup wpmetadata
 * \param self the item held by the GValue that was returned from the WpIterator
 *   of wp_metadata_new_iterator()
 * \returns (transfer none): the metadata value of the \a item
 * \since 0.5.0
 */
const gchar *
wp_metadata_item_get_value (WpMetadataItem * self)
{
  return self->value;
}

struct metadata_iterator_data
{
  WpProxy *metadata;
  struct pw_array *array;
  const struct item *item;
  guint32 subject;
};

static void
metadata_iterator_reset (WpIterator *it)
{
  struct metadata_iterator_data *it_data = wp_iterator_get_user_data (it);

  it_data->item = pw_array_first (it_data->array);
}

static gboolean
metadata_iterator_next (WpIterator *it, GValue *item)
{
  struct metadata_iterator_data *it_data = wp_iterator_get_user_data (it);

  while (pw_array_check (it_data->array, it_data->item)) {
    if ((it_data->subject == PW_ID_ANY ||
            it_data->subject == it_data->item->subject)) {
      g_autoptr (WpMetadataItem) mi = NULL;
      mi = wp_metadata_item_new (it_data->metadata, it_data->item->subject,
          it_data->item->key, it_data->item->type, it_data->item->value);
      g_value_init (item, WP_TYPE_METADATA_ITEM);
      g_value_take_boxed (item, g_steal_pointer (&mi));
      it_data->item++;
      return TRUE;
    }
    it_data->item++;
  }
  return FALSE;
}

static gboolean
metadata_iterator_fold (WpIterator *it, WpIteratorFoldFunc func, GValue *ret,
    gpointer data)
{
  struct metadata_iterator_data *it_data = wp_iterator_get_user_data (it);
  const struct item *i;

  pw_array_for_each (i, it_data->array) {
    if (it_data->subject == PW_ID_ANY || it_data->subject == i->subject) {
      g_auto (GValue) item = G_VALUE_INIT;
      g_autoptr (WpMetadataItem) mi = NULL;
      mi = wp_metadata_item_new (it_data->metadata, i->subject, i->key,
          i->type, i->value);
      g_value_init (&item, WP_TYPE_METADATA_ITEM);
      g_value_take_boxed (&item, g_steal_pointer (&mi));
      if (!func (&item, ret, data))
        return FALSE;
    }
  }
  return TRUE;
}

static void
metadata_iterator_finalize (WpIterator *it)
{
  struct metadata_iterator_data *it_data = wp_iterator_get_user_data (it);
  g_object_unref (it_data->metadata);
}

static const WpIteratorMethods metadata_iterator_methods = {
  .version = WP_ITERATOR_METHODS_VERSION,
  .reset = metadata_iterator_reset,
  .next = metadata_iterator_next,
  .fold = metadata_iterator_fold,
  .finalize = metadata_iterator_finalize,
};

static WpIterator *
metadata_iterator_new (WpProxy * metadata, struct pw_array * array,
    guint32 subject)
{
  WpIterator *it = wp_iterator_new (&metadata_iterator_methods,
      sizeof (struct metadata_iterator_data));
  struct metadata_iterator_data *it_data = wp_iterator_get_user_data (it);

  it_data->metadata = g_object_ref (metadata);
  it_data->array = array;
  it_data->item = pw_array_first (array);
  it_data->subject = subject;
  return it;
}

static const gchar *
metadata_find (struct pw_array * array, guint32 subject, const gchar * key,
    const gchar ** type)
{
  struct item *item = find_item (array, subject, key);

  if (type)
    *type = item ? item->type : NULL;
  return item ? item->value : NULL;
}

/*!
 * \brief Iterates over metadata items that matches the given \a subject.
 *
 * If no constraints are specified, the returned iterator iterates over all the
 * stored metadata.
 *
 * Note that this method works on cached metadata. When you change metadata
 * with wp_metadata_set(), this cache will be updated on the next round-trip
 * with the pipewire server.
 *
 * \ingroup wpmetadata
 * \param self a metadata object
 * \param subject the metadata subject id, or -1 (PW_ID_ANY)
 * \returns (transfer full): an iterator that iterates over the found metadata.
 *   The type of the iterator item is WpMetadataItem.
 */
WpIterator *
wp_metadata_new_iterator (WpMetadata * self, guint32 subject)
{
  g_return_val_if_fail (self != NULL, NULL);

  return metadata_iterator_new (WP_PROXY (self), &self->metadata, subject);
}

/*!
 * \brief Finds the metadata value given its \a subject and \a key.
 *
 * \ingroup wpmetadata
 * \param self a metadata object
 * \param subject the metadata subject id
 * \param key the metadata key name
 * \param type (out)(optional): the metadata type name
 * \returns the metadata string value, or NULL if not found.
 */
const gchar *
wp_metadata_find (WpMetadata * self, guint32 subject, const gchar * key,
  const gchar ** type)
{
  g_autoptr (WpIterator) it = NULL;
  g_auto (GValue) val = G_VALUE_INIT;
  it = wp_metadata_new_iterator (self, subject);
  for (; wp_iterator_next (it, &val); g_value_unset (&val)) {
    WpMetadataItem *mi = g_value_get_boxed (&val);
    const gchar *k = wp_metadata_item_get_key (mi);
    const gchar *t = wp_metadata_item_get_value_type (mi);
    const gchar *v = wp_metadata_item_get_value (mi);
    if (g_strcmp0 (k, key) == 0) {
      if (type)
        *type = t;
      g_value_unset (&val);
      return v;
    }
  }
  return NULL;
}

/*!
 * \brief Sets the metadata associated with the given \a subject and \a key.
 * Use NULL as a value to unset the given \a key and use NULL in both \a key
 * and \a value to remove all metadata associated with the given \a subject.
 *
 * \ingroup wpmetadata
 * \param self the metadata object
 * \param subject the subject id for which this metadata property is being set
 * \param key (nullable): the key to set, or NULL to remove all metadata for
 *   \a subject
 * \param type (nullable): the type of the value; NULL is synonymous to "string"
 * \param value (nullable): the value to set, or NULL to unset the given \a key
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call when
 *   the value is stored
 * \param user_data (closure): data for \a callback
 */
void
wp_metadata_set (WpMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data)
{
  g_return_if_fail (callback);

  wp_metadata_set_closure (self, subject, key, type, value, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Sets the metadata associated with the given \a subject and \a key,
 * invoking \a closure once the value is stored.
 *
 * PipeWire does not confirm the change, so the value is stored once its change
 * comes back, or right away if it is already stored. The closures are invoked
 * in the order of the changes, so that all the earlier changes are stored too.
 * If PipeWire refuses the change, for example because the client is not
 * allowed to change \a subject, \a closure is invoked with the error.
 *
 * \ingroup wpmetadata
 * \param self the metadata object
 * \param subject the subject id for which this metadata property is being set
 * \param key (nullable): the key to set, or NULL to remove all metadata for
 *   \a subject
 * \param type (nullable): the type of the value; NULL is synonymous to "string"
 * \param value (nullable): the value to set, or NULL to unset the given \a key
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the value is
 *   stored; call wp_metadata_change_finish() from it
 */
void
wp_metadata_set_closure (WpMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value,
    GCancellable * cancellable, GClosure * closure)
{
  gint res = -ENOTCONN;

  g_return_if_fail (WP_IS_METADATA (self));
  g_return_if_fail (closure);

  if (self->iface)
    res = pw_metadata_set_property (self->iface, subject, key, type, value);

  pending_change_add (self, res, subject, key, type, value, cancellable,
      closure);
}

/*!
 * \brief Clears permanently all stored metadata.
 * \ingroup wpmetadata
 * \param self the metadata object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call when
 *   all the metadata is removed
 * \param user_data (closure): data for \a callback
 */
void
wp_metadata_clear (WpMetadata * self, GCancellable * cancellable,
    GAsyncReadyCallback callback, gpointer user_data)
{
  g_return_if_fail (callback);

  wp_metadata_clear_closure (self, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Clears permanently all stored metadata, invoking \a closure once
 * it is removed.
 *
 * The metadata is removed once no value is stored anymore, or right away if
 * none is stored; see wp_metadata_set_closure() about the order of the
 * closures.
 *
 * \ingroup wpmetadata
 * \param self the metadata object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when all the
 *   metadata is removed; call wp_metadata_change_finish() from it
 */
void
wp_metadata_clear_closure (WpMetadata * self, GCancellable * cancellable,
    GClosure * closure)
{
  gint res = -ENOTCONN;

  g_return_if_fail (WP_IS_METADATA (self));
  g_return_if_fail (closure);

  if (self->iface)
    res = pw_metadata_clear (self->iface);

  pending_change_add (self, res, PW_ID_ANY, NULL, NULL, NULL, cancellable,
      closure);
}

/*!
 * \brief Finishes the operation started by wp_metadata_set() or
 * wp_metadata_clear()
 *
 * \ingroup wpmetadata
 * \param self the metadata object
 * \param res the async result
 * \param error (out)(optional): the reported error of the operation, if any
 * \returns TRUE if the value is stored, FALSE if there was an error
 */
gboolean
wp_metadata_change_finish (WpMetadata * self, GAsyncResult * res,
    GError ** error)
{
  g_return_val_if_fail (WP_IS_METADATA (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (res, self), FALSE);

  return g_task_propagate_boolean (G_TASK (res), error);
}

/*!
 * \struct WpImplMetadata
 * Implementation of a metadata object.
 *
 * Activate this object with WP_PROXY_FEATURE_BOUND to export it to PipeWire.
 * Its owner changes and reads its values with the wp_impl_metadata_*()
 * functions; other clients use the WpMetadata of its global.
 *
 * It is exported on the connection of the client context if the
 * "client-context" component is loaded, or else on the connection of the
 * core, which then cannot bind it: a WpMetadata of the core for this metadata
 * never finishes activating.
 *
 * \gsignals
 *
 * \par changed
 * \parblock
 * \code
 * void
 * changed_callback (WpImplMetadata * self,
 *                   guint subject,
 *                   gchar * key,
 *                   gchar * type,
 *                   gchar * value,
 *                   gpointer user_data)
 * \endcode
 * Emitted when a value changes, by the owner or by another client
 *
 * Parameters:
 * - `subject` - the subject id of the change
 * - `key` - the key, or NULL if all the keys of `subject` are removed
 * - `type` - the type of the value
 * - `value` - the value, or NULL if `key` is removed
 *
 * Flags: G_SIGNAL_RUN_LAST
 * \endparblock
 */
struct _WpImplMetadata
{
  WpProxy parent;

  /* Props */
  gchar *name;
  WpProperties *properties;

  struct pw_impl_metadata *impl;
  struct spa_hook impl_listener;
  struct pw_array metadata;   /* the values, only used on the main thread */
  struct pw_array stored;     /* the values of impl, under the loop lock */
};

enum {
  IMPL_SIGNAL_CHANGED,
  IMPL_N_SIGNALS,
};

static guint32 impl_signals[IMPL_N_SIGNALS] = {0};

enum {
  PROP_0,
  PROP_NAME,
  PROP_PROPERTIES,
  N_PROPS,
};

static GParamSpec *properties[N_PROPS] = { NULL, };

G_DEFINE_TYPE (WpImplMetadata, wp_impl_metadata, WP_TYPE_PROXY)

static void
wp_impl_metadata_init (WpImplMetadata * self)
{
  pw_array_init (&self->metadata, 4096);
  pw_array_init (&self->stored, 4096);
}

/* stores a change in values; returns TRUE if they changed */
static gboolean
store_property (struct pw_array * values, guint32 subject, const gchar * key,
    const gchar * type, const gchar * value)
{
  struct item *item;

  if (!key)
    return clear_subject (values, subject) > 0;

  item = find_item (values, subject, key);
  if (!value) {
    if (!item)
      return FALSE;
    clear_item (item);
    pw_array_remove (values, item);
    return TRUE;
  }

  if (!type)
    type = "string";
  if (item) {
    if (g_str_equal (item->type, type) && g_str_equal (item->value, value))
      return FALSE;
    clear_item (item);
  } else {
    item = pw_array_add (values, sizeof (*item));
    g_return_val_if_fail (item, FALSE);
  }
  set_item (item, subject, key, type, value);
  return TRUE;
}

/* updates a key of the values of the main thread from the stored ones and
   notifies it if it changed */
static void
sync_key (WpImplMetadata * self, guint32 subject, const gchar * key)
{
  g_autofree gchar *type = NULL;
  g_autofree gchar *value = NULL;
  struct item *item;

  wp_proxy_lock (WP_PROXY (self));
  item = find_item (&self->stored, subject, key);
  if (item) {
    type = g_strdup (item->type);
    value = g_strdup (item->value);
  }
  wp_proxy_unlock (WP_PROXY (self));

  if (store_property (&self->metadata, subject, key, type, value))
    g_signal_emit (self, impl_signals[IMPL_SIGNAL_CHANGED], 0, subject, key,
        type, value);
}

/* removes the keys of a subject that are no longer stored, notifying the
   subject as removed if none is left */
static void
sync_subject (WpImplMetadata * self, guint32 subject)
{
  g_autoptr (GPtrArray) keys = g_ptr_array_new_with_free_func (g_free);
  gboolean empty;
  struct item *item;

  wp_proxy_lock (WP_PROXY (self));
  empty = !find_item (&self->stored, subject, NULL);
  pw_array_for_each (item, &self->metadata) {
    if (item->subject == subject)
      g_ptr_array_add (keys, g_strdup (item->key));
  }
  wp_proxy_unlock (WP_PROXY (self));

  if (empty) {
    if (clear_subject (&self->metadata, subject) > 0)
      g_signal_emit (self, impl_signals[IMPL_SIGNAL_CHANGED], 0, subject,
          NULL, NULL, NULL);
    return;
  }
  for (guint i = 0; i < keys->len; i++)
    sync_key (self, subject, g_ptr_array_index (keys, i));
}

static void
sync_values (WpImplMetadata * self, guint32 subject, const gchar * key)
{
  if (key)
    sync_key (self, subject, key);
  else
    sync_subject (self, subject);
}

/* a change of another client, passed to the main thread */
typedef struct _ImplEvent ImplEvent;
struct _ImplEvent
{
  WpImplMetadata *self;
  guint32 subject;
  gchar *key;
};

static void
impl_event_sync (ImplEvent * e)
{
  sync_values (e->self, e->subject, e->key);
}

static void
impl_event_free (ImplEvent * e)
{
  g_clear_object (&e->self);
  g_free (e->key);
  g_slice_free (ImplEvent, e);
}

/* called with the loop lock held for every change of impl; stored follows
   impl in order, and the values of the main thread are synced from it later,
   as it may have changed again by then */
static int
impl_event_property (void *data, uint32_t subject, const char *key,
    const char *type, const char *value)
{
  WpImplMetadata *self = WP_IMPL_METADATA (data);
  WpClientContext *ctx = wp_proxy_get_client_context (WP_PROXY (self));

  store_property (&self->stored, subject, key, type, value);

  if (ctx && wp_client_context_in_thread (ctx)) {
    /* a change of another client */
    ImplEvent *e = g_slice_new0 (ImplEvent);
    e->self = g_object_ref (self);
    e->subject = subject;
    e->key = g_strdup (key);
    wp_client_context_queue_in_main (ctx, (WpClientContextFunc) impl_event_sync,
        e, (GDestroyNotify) impl_event_free);
  } else if (!ctx) {
    /* without a client context, all the changes come on the main thread */
    sync_values (self, subject, key);
  }
  /* else it is our change, synced by impl_metadata_change() once unlocked */
  return 0;
}

static const struct pw_impl_metadata_events impl_events = {
  PW_VERSION_IMPL_METADATA_EVENTS,
  .property = impl_event_property,
};

static void
wp_impl_metadata_constructed (GObject * object)
{
  WpImplMetadata *self = WP_IMPL_METADATA (object);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));
  WpClientContext *ctx = wp_proxy_get_client_context (WP_PROXY (self));
  struct pw_properties *props = self->properties ?
      wp_properties_to_pw_properties (self->properties) : NULL;

  /* the metadata runs on the loop thread of the client context, if any */
  wp_proxy_lock (WP_PROXY (self));
  self->impl = pw_context_create_metadata (
      wp_context_get_pw_context (ctx ? WP_CONTEXT (ctx) :
          WP_CONTEXT (wp_core_get_main_context (core))),
      self->name, props, 0);
  if (self->impl)
    pw_impl_metadata_add_listener (self->impl, &self->impl_listener,
        &impl_events, self);
  wp_proxy_unlock (WP_PROXY (self));

  g_warn_if_fail (self->impl);

  G_OBJECT_CLASS (wp_impl_metadata_parent_class)->constructed (object);
}

static void
wp_impl_metadata_destroy_impl (gpointer data)
{
  WpImplMetadata *self = WP_IMPL_METADATA (data);
  if (self->impl)
    spa_hook_remove (&self->impl_listener);
  g_clear_pointer (&self->impl, pw_impl_metadata_destroy);
}

static void
wp_impl_metadata_finalize (GObject * object)
{
  WpImplMetadata *self = WP_IMPL_METADATA (object);
  WpClientContext *ctx = wp_proxy_get_client_context (WP_PROXY (self));

  if (ctx)
    wp_client_context_run_in_thread_sync (ctx, wp_impl_metadata_destroy_impl,
        self);
  else
    wp_impl_metadata_destroy_impl (self);

  clear_items (&self->metadata);
  pw_array_clear (&self->metadata);
  clear_items (&self->stored);
  pw_array_clear (&self->stored);

  /* Props */
  g_clear_pointer (&self->properties, wp_properties_unref);
  g_clear_pointer (&self->name, g_free);

  G_OBJECT_CLASS (wp_impl_metadata_parent_class)->finalize (object);
}

static void
wp_impl_metadata_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpImplMetadata *self = WP_IMPL_METADATA (object);

  switch (property_id) {
  case PROP_NAME:
    g_clear_pointer (&self->name, g_free);
    self->name = g_value_dup_string (value);
    break;
  case PROP_PROPERTIES:
    g_clear_pointer (&self->properties, wp_properties_unref);
    self->properties = g_value_dup_boxed (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_impl_metadata_get_property (GObject * object, guint property_id,
    GValue * value, GParamSpec * pspec)
{
  WpImplMetadata *self = WP_IMPL_METADATA (object);

  switch (property_id) {
  case PROP_NAME:
    g_value_set_string (value, self->name);
    break;
  case PROP_PROPERTIES:
    g_value_set_boxed (value, self->properties);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static WpObjectFeatures
wp_impl_metadata_get_supported_features (WpObject * object)
{
  return WP_PROXY_FEATURE_BOUND;
}

enum {
  STEP_EXPORT = WP_TRANSITION_STEP_CUSTOM_START,
};

static guint
wp_impl_metadata_activate_get_next_step (WpObject * object,
    WpFeatureActivationTransition * transition, guint step,
    WpObjectFeatures missing)
{
  g_return_val_if_fail (missing == WP_PROXY_FEATURE_BOUND,
      WP_TRANSITION_STEP_ERROR);

  return STEP_EXPORT;
}

static void
wp_impl_metadata_activate_execute_step (WpObject * object,
    WpFeatureActivationTransition * transition, guint step,
    WpObjectFeatures missing)
{
  WpImplMetadata *self = WP_IMPL_METADATA (object);

  switch (step) {
  case STEP_EXPORT: {
    g_autoptr (WpCore) core = wp_object_get_core (object);
    struct pw_core *pw_core;
    struct pw_proxy *proxy;
    gint err;

    if (!self->impl) {
      wp_transition_return_error (WP_TRANSITION (transition), g_error_new (
              WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
              "failed to create metadata"));
      return;
    }

    pw_core = core ? wp_proxy_get_export_pw_core (WP_PROXY (self), core) : NULL;
    if (!pw_core) {
      wp_transition_return_error (WP_TRANSITION (transition), g_error_new (
              WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
              "The WirePlumber core is not connected; "
              "object cannot be exported to PipeWire"));
      return;
    }

    /* export and start listening in one locked section, so that the loop
       thread cannot deliver the "bound" event before we are listening */
    wp_proxy_lock (WP_PROXY (self));
    proxy = pw_core_export (pw_core, PW_TYPE_INTERFACE_Metadata,
        &pw_impl_metadata_get_properties (self->impl)->dict,
        pw_impl_metadata_get_implementation (self->impl), 0);
    err = errno;
    if (proxy)
      wp_proxy_set_pw_proxy (WP_PROXY (self), proxy);
    wp_proxy_unlock (WP_PROXY (self));

    /* without a proxy, "bound" never comes and the transition would hang */
    if (!proxy)
      wp_transition_return_error (WP_TRANSITION (transition),
          g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
              "failed to export metadata: %s", g_strerror (err)));
    break;
  }
  case WP_TRANSITION_STEP_ERROR:
    break;
  default:
    g_assert_not_reached ();
  }
}

static void
wp_impl_metadata_class_init (WpImplMetadataClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpObjectClass *wpobject_class = (WpObjectClass *) klass;
  WpProxyClass *proxy_class = (WpProxyClass *) klass;

  object_class->constructed = wp_impl_metadata_constructed;
  object_class->finalize = wp_impl_metadata_finalize;
  object_class->set_property = wp_impl_metadata_set_property;
  object_class->get_property = wp_impl_metadata_get_property;

  wpobject_class->get_supported_features =
      wp_impl_metadata_get_supported_features;
  wpobject_class->activate_get_next_step =
      wp_impl_metadata_activate_get_next_step;
  wpobject_class->activate_execute_step =
      wp_impl_metadata_activate_execute_step;

  proxy_class->pw_iface_type = PW_TYPE_INTERFACE_Metadata;
  proxy_class->pw_iface_version = PW_VERSION_METADATA;

  properties[PROP_NAME] = g_param_spec_string ("name", "name", "The metadata name", "",
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  properties[PROP_PROPERTIES] = g_param_spec_boxed ("properties", "properties",
      "The metadata properties", WP_TYPE_PROPERTIES,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);

  impl_signals[IMPL_SIGNAL_CHANGED] = g_signal_new ("changed",
      G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 4, G_TYPE_UINT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
}

/*!
 * \brief Creates a new metadata implementation
 * \ingroup wpmetadata
 * \param core the core
 * \returns (transfer full): a new WpImplMetadata
 */
WpImplMetadata *
wp_impl_metadata_new (WpCore * core)
{
  return wp_impl_metadata_new_full (core, NULL, NULL);
}

/*!
 * \brief Creates a new metadata implementation with name and properties
 * \ingroup wpmetadata
 * \param core the core
 * \param name (nullable): the metadata name
 * \param properties (nullable) (transfer full): the metadata properties
 * \returns (transfer full): a new WpImplMetadata
 * \since 0.4.3
 */
WpImplMetadata *
wp_impl_metadata_new_full (WpCore * core, const gchar *name,
    WpProperties *properties)
{
  g_autoptr (WpProperties) props = properties;
  g_autoptr (WpClientContext) ctx = NULL;

  g_return_val_if_fail (WP_IS_CORE (core), NULL);

  ctx = wp_client_context_find (core);
  return g_object_new (WP_TYPE_IMPL_METADATA,
      "core", core,
      "client-context", ctx,
      "name", name,
      "properties", props,
      NULL);
}

/* runs a change on impl and syncs the values of the main thread with it */
static void
impl_metadata_change (WpImplMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value, gboolean clear)
{
  g_autoptr (GArray) subjects = g_array_new (FALSE, FALSE, sizeof (guint32));
  struct item *item;

  g_return_if_fail (self->impl);

  if (clear) {
    pw_array_for_each (item, &self->metadata)
      g_array_append_val (subjects, item->subject);
  } else {
    g_array_append_val (subjects, subject);
  }

  wp_proxy_lock (WP_PROXY (self));
  if (clear)
    pw_metadata_clear (pw_impl_metadata_get_implementation (self->impl));
  else
    pw_impl_metadata_set_property (self->impl, subject, key, type, value);
  wp_proxy_unlock (WP_PROXY (self));

  for (guint i = 0; i < subjects->len; i++)
    sync_values (self, g_array_index (subjects, guint32, i),
        clear ? NULL : key);
}

/*!
 * \brief Sets the metadata associated with the given \a subject and \a key.
 * Use NULL as a value to unset the given \a key and use NULL in both \a key
 * and \a value to remove all metadata associated with the given \a subject.
 *
 * The change is stored right away. The values set before the metadata is
 * exported are its initial values.
 *
 * \ingroup wpmetadata
 * \param self the metadata implementation
 * \param subject the subject id for which this metadata property is being set
 * \param key (nullable): the key to set, or NULL to remove all metadata for
 *   \a subject
 * \param type (nullable): the type of the value; NULL is synonymous to "string"
 * \param value (nullable): the value to set, or NULL to unset the given \a key
 * \since 0.6.0
 */
void
wp_impl_metadata_set (WpImplMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value)
{
  g_return_if_fail (WP_IS_IMPL_METADATA (self));

  impl_metadata_change (self, subject, key, type, value, FALSE);
}

/*!
 * \brief Removes all the metadata
 * \ingroup wpmetadata
 * \param self the metadata implementation
 * \since 0.6.0
 */
void
wp_impl_metadata_clear (WpImplMetadata * self)
{
  g_return_if_fail (WP_IS_IMPL_METADATA (self));

  impl_metadata_change (self, 0, NULL, NULL, NULL, TRUE);
}

/*!
 * \brief Finds the metadata value given its \a subject and \a key.
 *
 * \ingroup wpmetadata
 * \param self the metadata implementation
 * \param subject the metadata subject id
 * \param key the metadata key name
 * \param type (out)(optional): the metadata type name
 * \returns the metadata string value, or NULL if not found.
 * \since 0.6.0
 */
const gchar *
wp_impl_metadata_find (WpImplMetadata * self, guint32 subject,
    const gchar * key, const gchar ** type)
{
  g_return_val_if_fail (WP_IS_IMPL_METADATA (self), NULL);
  g_return_val_if_fail (key, NULL);

  return metadata_find (&self->metadata, subject, key, type);
}

/*!
 * \brief Iterates over metadata items that matches the given \a subject.
 *
 * \ingroup wpmetadata
 * \param self the metadata implementation
 * \param subject the metadata subject id, or -1 (PW_ID_ANY)
 * \returns (transfer full): an iterator that iterates over the found metadata.
 *   The type of the iterator item is WpMetadataItem.
 * \since 0.6.0
 */
WpIterator *
wp_impl_metadata_new_iterator (WpImplMetadata * self, guint32 subject)
{
  g_return_val_if_fail (WP_IS_IMPL_METADATA (self), NULL);

  return metadata_iterator_new (WP_PROXY (self), &self->metadata, subject);
}
