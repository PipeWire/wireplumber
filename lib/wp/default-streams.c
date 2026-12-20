/* WirePlumber
 *
 * Copyright © 2021 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include <pipewire/keys.h>

#include "default-streams.h"
#include "object-manager.h"
#include "metadata.h"
#include "spa-json.h"
#include "connection.h"
#include "log.h"
#include "error.h"
#include "core.h"

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-default-streams")

enum {
  AUDIO_SINK,
  AUDIO_SOURCE,
  VIDEO_SOURCE,
  N_DEFAULT_STREAMS
};

static const gchar * DEFAULT_KEY[N_DEFAULT_STREAMS] = {
  [AUDIO_SINK] = "default.audio.sink",
  [AUDIO_SOURCE] = "default.audio.source",
  [VIDEO_SOURCE] = "default.video.source",
};

static const gchar * DEFAULT_TYPE_STR[N_DEFAULT_STREAMS] = {
  [AUDIO_SINK] = "Audio/Sink",
  [AUDIO_SOURCE] = "Audio/Source",
  [VIDEO_SOURCE] = "Video/Source",
};

static const gchar * DEFAULT_CONFIG_KEY[N_DEFAULT_STREAMS] = {
  [AUDIO_SINK] = "default.configured.audio.sink",
  [AUDIO_SOURCE] = "default.configured.audio.source",
  [VIDEO_SOURCE] = "default.configured.video.source",
};

typedef struct _WpDefaultStream WpDefaultStream;
struct _WpDefaultStream
{
  gchar *node_name;
  gchar *stream_name;
  gchar *config_node_name;
  gchar *config_stream_name;
};

/* WpDefaultStreams */

/*! \defgroup wpdefaultstreams WpDefaultStreams */
/*!
 * \struct WpDefaultStreams
 *
 * WpDefaultStreams tracks the default and the configured default
 * streams of each media class ("Audio/Sink", "Audio/Source" and
 * "Video/Source"). It reads them from the "default" metadata, where each
 * default is stored as the name of a node and the port group of the stream.
 *
 * When activated with the WP_PLUGIN_FEATURE_ENABLED feature,
 * the object starts watching the "default" metadata and the streams.
 *
 * \gsignals
 *
 * \par changed
 * \parblock
 * \code
 * void
 * changed_callback (WpDefaultStreams * self,
 *                   gpointer user_data)
 * \endcode
 * Emitted when any of the default streams changes, after a round trip with
 * the PipeWire server.
 *
 * Flags: G_SIGNAL_RUN_LAST
 * \endparblock
 */

struct _WpDefaultStreams
{
  WpPlugin parent;

  WpDefaultStream defaults[N_DEFAULT_STREAMS];
  WpObjectManager *om;
};

enum {
  SIGNAL_CHANGED,
  N_SIGNALS
};

static guint signals[N_SIGNALS] = {0};

G_DEFINE_TYPE (WpDefaultStreams, wp_default_streams, WP_TYPE_PLUGIN)

static void
wp_default_streams_init (WpDefaultStreams * self)
{
}

static void
sync_changed_notification (WpConnection * connection, GAsyncResult * res,
    WpDefaultStreams * self)
{
  g_autoptr (GError) error = NULL;
  if (wp_connection_sync_finish (connection, res, &error) < 0) {
    wp_warning_object (self, "core sync error: %s", error->message);
    return;
  }

  g_signal_emit (self, signals[SIGNAL_CHANGED], 0);
}

static void
schedule_changed_notification (WpDefaultStreams *self)
{
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));
  g_return_if_fail (core);
  wp_connection_sync_closure (wp_core_get_connection (core),
      NULL, g_cclosure_new_object (
      G_CALLBACK (sync_changed_notification), G_OBJECT (self)));
}

static void
on_metadata_changed (WpMetadata *m, guint32 subject,
    const gchar *key, const gchar *type, const gchar *value, gpointer d)
{
  WpDefaultStreams * self = WP_DEFAULT_STREAMS (d);
  gchar *new_value = NULL;
  gchar *new_stream = NULL;

  if (subject != 0)
    return;

  for (gint i = 0; i < N_DEFAULT_STREAMS; i++) {
    if (!g_strcmp0 (key, DEFAULT_KEY[i])) {

      if (value && !g_strcmp0 (type, "Spa:String:JSON")) {
        g_autoptr (WpSpaJson) json = wp_spa_json_new_wrap_string (value);
        wp_spa_json_object_get (json, "name", "s", &new_value, NULL);
        wp_spa_json_object_get (json, "stream", "s", &new_stream, NULL);
      }

      wp_debug_object (m, "'%s' changed from '%s' (stream '%s') -> '%s' "
          "(stream '%s')", key, self->defaults[i].node_name,
          self->defaults[i].stream_name, new_value, new_stream);

      g_clear_pointer (&self->defaults[i].node_name, g_free);
      g_clear_pointer (&self->defaults[i].stream_name, g_free);
      self->defaults[i].node_name = new_value;
      self->defaults[i].stream_name = new_stream;

      schedule_changed_notification (self);
      break;
    } else if (!g_strcmp0 (key, DEFAULT_CONFIG_KEY[i])) {

      if (value && !g_strcmp0 (type, "Spa:String:JSON")) {
        g_autoptr (WpSpaJson) json = wp_spa_json_new_wrap_string (value);
        wp_spa_json_object_get (json, "name", "s", &new_value, NULL);
        wp_spa_json_object_get (json, "stream", "s", &new_stream, NULL);
      }

      wp_debug_object (m, "'%s' changed from '%s' (stream '%s') -> '%s' "
          "(stream '%s')", key, self->defaults[i].config_node_name,
          self->defaults[i].config_stream_name, new_value, new_stream);

      g_clear_pointer (&self->defaults[i].config_node_name, g_free);
      g_clear_pointer (&self->defaults[i].config_stream_name, g_free);
      self->defaults[i].config_node_name = new_value;
      self->defaults[i].config_stream_name = new_stream;
      break;
    }
  }
}

static void
on_metadata_added (WpObjectManager *om, WpObject *obj,
    WpDefaultStreams * self)
{
  if (WP_IS_METADATA (obj)) {
    g_autoptr (WpIterator) it = wp_metadata_new_iterator (WP_METADATA (obj), 0);
    g_auto (GValue) val = G_VALUE_INIT;

    for (; wp_iterator_next (it, &val); g_value_unset (&val)) {
      WpMetadataItem *mi = g_value_get_boxed (&val);
      guint32 subject = wp_metadata_item_get_subject (mi);
      const gchar *key = wp_metadata_item_get_key (mi);
      const gchar *type = wp_metadata_item_get_value_type (mi);
      const gchar *value = wp_metadata_item_get_value (mi);
      on_metadata_changed (WP_METADATA (obj), subject, key, type, value, self);
    }

    g_signal_connect_object (obj, "changed",
        G_CALLBACK (on_metadata_changed), self, 0);
  }
}

/* the metadata proxy is shared with other object managers, so it can still
   emit "changed" after the object manager is dropped */
static void
clear_state (WpDefaultStreams * self)
{
  if (self->om) {
    g_autoptr (WpIterator) it = wp_object_manager_new_filtered_iterator (
        self->om, WP_TYPE_METADATA, NULL);
    g_auto (GValue) val = G_VALUE_INIT;

    for (; wp_iterator_next (it, &val); g_value_unset (&val))
      g_signal_handlers_disconnect_by_func (g_value_get_object (&val),
          G_CALLBACK (on_metadata_changed), self);
  }
  g_clear_object (&self->om);

  for (guint i = 0; i < N_DEFAULT_STREAMS; i++) {
    g_clear_pointer (&self->defaults[i].node_name, g_free);
    g_clear_pointer (&self->defaults[i].stream_name, g_free);
    g_clear_pointer (&self->defaults[i].config_node_name, g_free);
    g_clear_pointer (&self->defaults[i].config_stream_name, g_free);
  }
}

static void
on_om_installed (WpObjectManager * om, GAsyncResult * res, gpointer d)
{
  g_autoptr (WpTransition) transition = WP_TRANSITION (d);
  WpDefaultStreams * self = wp_transition_get_source_object (transition);
  g_autoptr (GError) error = NULL;

  /* ignore an object manager that was dropped while installing */
  if (om != self->om)
    return;

  if (!wp_object_activate_finish (WP_OBJECT (om), res, &error)) {
    /* disable() only runs while enabled, so clean up here */
    clear_state (self);
    wp_transition_return_error (transition, g_steal_pointer (&error));
    return;
  }

  wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
}

static void
wp_default_streams_enable (WpPlugin * plugin, WpTransition * transition)
{
  WpDefaultStreams * self = WP_DEFAULT_STREAMS (plugin);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));

  g_return_if_fail (self->om == NULL);

  /* Create the metadata and streams object manager */
  self->om = wp_object_manager_new (core);
  wp_object_manager_add_interest (self->om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s",
      "default", NULL);
  wp_object_manager_add_interest (self->om, WP_TYPE_STREAM, NULL);
  wp_object_manager_request_object_features (self->om,
      WP_TYPE_METADATA, WP_OBJECT_FEATURES_ALL);
  g_signal_connect_object (self->om, "object-added",
      G_CALLBACK (on_metadata_added), self, 0);
  wp_object_activate (WP_OBJECT (self->om),
      WP_OBJECT_MANAGER_FEATURE_INSTALLED, NULL,
      (GAsyncReadyCallback) on_om_installed, g_object_ref (transition));
}

static void
wp_default_streams_disable (WpPlugin * plugin)
{
  clear_state (WP_DEFAULT_STREAMS (plugin));
}

static void
wp_default_streams_class_init (WpDefaultStreamsClass * klass)
{
  WpPluginClass *plugin_class = (WpPluginClass *) klass;

  plugin_class->enable = wp_default_streams_enable;
  plugin_class->disable = wp_default_streams_disable;

  signals[SIGNAL_CHANGED] = g_signal_new (
      "changed", G_TYPE_FROM_CLASS (klass),
      G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static gint
get_default_index (const gchar * media_class)
{
  for (gint i = 0; i < N_DEFAULT_STREAMS; i++)
    if (!g_strcmp0 (media_class, DEFAULT_TYPE_STR[i]))
      return i;
  return -1;
}

/* A default audio source can also be the monitor of a sink */
static gboolean
is_default_shape (gint i, WpStreamShape shape)
{
  switch (i) {
    case AUDIO_SINK:
      return shape == WP_STREAM_SHAPE_SINK;
    case AUDIO_SOURCE:
      return shape == WP_STREAM_SHAPE_SOURCE || shape == WP_STREAM_SHAPE_SINK;
    case VIDEO_SOURCE:
      return shape == WP_STREAM_SHAPE_SOURCE;
    default:
      return FALSE;
  }
}

/*!
 * \brief Gets the default stream of the given media class
 *
 * This is the stream of the default node that has the default port group, or
 * the first stream of the default node if there is no such stream.
 *
 * \ingroup wpdefaultstreams
 * \since 0.6.0
 * \param self the default streams object
 * \param media_class the media class: "Audio/Sink", "Audio/Source" or
 *    "Video/Source"
 * \returns (transfer full) (nullable): the default stream, or NULL if there
 *    is none
 */
WpStream *
wp_default_streams_get_stream (WpDefaultStreams *self, const gchar *media_class)
{
  g_autoptr (WpIterator) it = NULL;
  g_auto (GValue) val = G_VALUE_INIT;
  WpStream *fallback = NULL;
  gint i;

  g_return_val_if_fail (WP_IS_DEFAULT_STREAMS (self), NULL);

  i = get_default_index (media_class);
  if (i == -1 || !self->om || !self->defaults[i].node_name)
    return NULL;

  it = wp_object_manager_new_filtered_iterator (self->om,
      i == VIDEO_SOURCE ? WP_TYPE_VIDEO_STREAM : WP_TYPE_AUDIO_STREAM,
      WP_CONSTRAINT_TYPE_WP_PROPERTY,
      PW_KEY_NODE_NAME, "=s", self->defaults[i].node_name,
      NULL);
  for (; wp_iterator_next (it, &val); g_value_unset (&val)) {
    WpStream *stream = g_value_get_object (&val);

    if (!is_default_shape (i, wp_stream_get_shape (stream)))
      continue;

    if (!self->defaults[i].stream_name ||
        !g_strcmp0 (self->defaults[i].stream_name,
            wp_stream_get_port_group (stream))) {
      g_clear_object (&fallback);
      return g_object_ref (stream);
    }

    if (!fallback)
      fallback = g_object_ref (stream);
  }

  return fallback;
}

/*!
 * \brief Gets the configured default stream of the given media class
 * \ingroup wpdefaultstreams
 * \since 0.6.0
 * \param self the default streams object
 * \param media_class the media class: "Audio/Sink", "Audio/Source" or
 *    "Video/Source"
 * \param node_name (out) (optional) (transfer none): the node name of the
 *    configured default stream
 * \param stream_name (out) (optional) (transfer none) (nullable): the name
 *    (port group) of the configured default stream, or NULL if it has none
 * \returns TRUE if there is a configured default stream, FALSE otherwise; the
 *    output parameters are only set when TRUE is returned
 */
gboolean
wp_default_streams_get_configured_stream (WpDefaultStreams *self,
    const gchar *media_class, const gchar **node_name,
    const gchar **stream_name)
{
  gint i;

  g_return_val_if_fail (WP_IS_DEFAULT_STREAMS (self), FALSE);

  i = get_default_index (media_class);
  if (i == -1 || !self->defaults[i].config_node_name)
    return FALSE;

  if (node_name)
    *node_name = self->defaults[i].config_node_name;
  if (stream_name)
    *stream_name = self->defaults[i].config_stream_name;
  return TRUE;
}

/* a change of the configured stream waiting for the metadata to store it */
typedef struct _ConfiguredStreamChange ConfiguredStreamChange;
struct _ConfiguredStreamChange
{
  GTask *task;
  GClosure *closure;
};

static ConfiguredStreamChange *
configured_stream_change_new (WpDefaultStreams * self,
    GCancellable * cancellable, GClosure * closure)
{
  ConfiguredStreamChange *c = g_slice_new0 (ConfiguredStreamChange);

  g_closure_sink (g_closure_ref (closure));
  if (G_CLOSURE_NEEDS_MARSHAL (closure))
    g_closure_set_marshal (closure, g_cclosure_marshal_VOID__OBJECT);
  c->task = g_task_new (self, cancellable, NULL, NULL);
  c->closure = closure;
  return c;
}

static void
configured_stream_change_free (ConfiguredStreamChange * c)
{
  g_clear_pointer (&c->closure, g_closure_unref);
  g_clear_object (&c->task);
  g_slice_free (ConfiguredStreamChange, c);
}

static void
complete_configured_stream_change (ConfiguredStreamChange * c, GError * error)
{
  GValue values[2] = { G_VALUE_INIT, G_VALUE_INIT };

  if (error)
    g_task_return_error (c->task, error);
  else
    g_task_return_boolean (c->task, TRUE);

  /* the task has no callback, so the closure is invoked right away */
  g_value_init (&values[0], G_TYPE_OBJECT);
  g_value_init (&values[1], G_TYPE_OBJECT);
  g_value_set_object (&values[0], g_task_get_source_object (c->task));
  g_value_set_object (&values[1], c->task);
  g_closure_invoke (c->closure, NULL, 2, values, NULL);
  g_value_unset (&values[0]);
  g_value_unset (&values[1]);

  configured_stream_change_free (c);
}

static void
on_configured_stream_set (WpMetadata * m, GAsyncResult * res,
    ConfiguredStreamChange * c)
{
  GError *error = NULL;

  wp_metadata_change_finish (m, res, &error);
  complete_configured_stream_change (c, error);
}

/*!
 * \brief Sets the configured default stream of the given media class
 * \ingroup wpdefaultstreams
 * \since 0.6.0
 * \param self the default streams object
 * \param media_class the media class: "Audio/Sink", "Audio/Source" or
 *    "Video/Source"
 * \param node_name (nullable): the name of the node, or NULL to clear the
 *    configured default stream
 * \param stream_name (nullable): the name (port group) of the stream
 * \param cancellable (nullable): a cancellable for the change
 * \param callback (scope async): called once the default metadata
 *    has stored the change, or with an error if the change failed
 * \param user_data (closure): data to pass to \a callback
 */
void
wp_default_streams_set_configured_stream (
    WpDefaultStreams *self, const gchar *media_class,
    const gchar *node_name, const gchar *stream_name,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data)
{
  g_return_if_fail (callback);

  wp_default_streams_set_configured_stream_closure (self, media_class,
      node_name, stream_name, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Sets the configured default stream of the given media class
 * \ingroup wpdefaultstreams
 * \param self the default streams object
 * \param media_class the media class: "Audio/Sink", "Audio/Source" or
 *    "Video/Source"
 * \param node_name (nullable): the name of the node, or NULL to clear the
 *    configured default stream
 * \param stream_name (nullable): the name (port group) of the stream
 * \param cancellable (nullable): a cancellable for the change
 * \param closure (transfer floating): a GAsyncReadyCallback wrapped in a
 *    GClosure,
 *    invoked once the default metadata has stored the change, or with an
 *    error if the change failed
 */
void
wp_default_streams_set_configured_stream_closure (
    WpDefaultStreams *self, const gchar *media_class,
    const gchar *node_name, const gchar *stream_name,
    GCancellable * cancellable, GClosure * closure)
{
  g_autoptr (WpMetadata) m = NULL;
  ConfiguredStreamChange *c;
  GError *error = NULL;
  gint i;

  g_return_if_fail (WP_IS_DEFAULT_STREAMS (self));
  g_return_if_fail (closure);

  c = configured_stream_change_new (self, cancellable, closure);

  i = get_default_index (media_class);
  if (i == -1)
    error = g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "Invalid default media class '%s'", media_class);
  else if (self->om)
    m = wp_object_manager_lookup (self->om, WP_TYPE_METADATA, NULL);
  if (!error && !m)
    error = g_error_new (WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_SERVICE_UNAVAILABLE,
        "The default metadata is not available");
  if (error) {
    complete_configured_stream_change (c, error);
    return;
  }

  if (node_name) {
    g_autoptr (WpSpaJsonBuilder) b = wp_spa_json_builder_new_object ();
    g_autoptr (WpSpaJson) json = NULL;
    wp_spa_json_builder_add_property (b, "name");
    wp_spa_json_builder_add_string (b, node_name);
    if (stream_name) {
      wp_spa_json_builder_add_property (b, "stream");
      wp_spa_json_builder_add_string (b, stream_name);
    }
    json = wp_spa_json_builder_end (b);
    wp_metadata_set (m, 0, DEFAULT_CONFIG_KEY[i], "Spa:String:JSON",
        wp_spa_json_get_data (json), cancellable,
        (GAsyncReadyCallback) on_configured_stream_set, c);
  } else {
    wp_metadata_set (m, 0, DEFAULT_CONFIG_KEY[i], NULL, NULL, cancellable,
        (GAsyncReadyCallback) on_configured_stream_set, c);
  }
}

/*!
 * \brief Finishes a change of the configured default stream
 * \ingroup wpdefaultstreams
 * \param self the default streams object
 * \param res the async result
 * \param error (out)(optional): the error of the change, if any
 * \returns TRUE if the default metadata stored the change, FALSE otherwise
 */
gboolean
wp_default_streams_set_configured_stream_finish (WpDefaultStreams *self,
    GAsyncResult * res, GError ** error)
{
  g_return_val_if_fail (WP_IS_DEFAULT_STREAMS (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (res, self), FALSE);

  return g_task_propagate_boolean (G_TASK (res), error);
}
