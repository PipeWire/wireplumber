/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "proxy.h"
#include "log.h"
#include "error.h"
#include "core.h"
#include "private/proxy.h"

#include <pipewire/pipewire.h>
#include <spa/utils/hook.h>
#include <spa/utils/result.h>

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-proxy")

/*! \defgroup wpproxy WpProxy */
/*!
 * \struct WpProxy
 *
 * Base class for all objects that expose PipeWire objects using `pw_proxy`
 * underneath.
 *
 * This base class cannot be instantiated. It provides handling of
 * pw_proxy's events and exposes common functionality.
 *
 * \gproperties
 *
 * \gproperty{bound-id, guint, G_PARAM_READABLE,
 *   The id that this object has on the registry}
 *
 * \gproperty{pw-proxy, gpointer, G_PARAM_READABLE,
 *   The `struct pw_proxy *`}
 *
 * \gproperty{client-context, WpClientContext *,
 *   G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The client context that the object of this proxy lives in; NULL means the
 *   main context}
 *
 * \gsignals
 *
 * \par bound
 * \parblock
 * \code
 * void
 * bound_callback (WpProxy * self,
 *                 guint id,
 *                 gpointer user_data)
 * \endcode
 * Parameters:
 * - `id` - the bound id of the proxy
 *
 * Flags: G_SIGNAL_RUN_FIRST
 * \endparblock
 *
 * \par pw-proxy-created
 * \parblock
 * \code
 * void
 * pw_proxy_created_callback (WpProxy * self,
 *                            gpointer object,
 *                            gpointer user_data)
 * \endcode
 * Parameters:
 * - `object` - pointer to the pw_proxy that was just created
 *
 * Flags: G_SIGNAL_RUN_FIRST
 * \endparblock
 *
 * \par pw-proxy-destroyed
 * \parblock
 * \code
 * void
 * pw_proxy_destroyed_callback (WpProxy * self,
 *                              gpointer user_data)
 * \endcode
 * Flags: G_SIGNAL_RUN_FIRST
 * \endparblock
 *
 * \par error
 * \parblock
 * \code
 * void
 * error_callback (WpProxy * self,
 *                 gint seq, gint res, const gchar *message,
 *                 gpointer user_data)
 * \endcode
 * Emitted when an error occurs on the remote object.
 * The parameters are exactly the same as on the underlying pw_proxy error
 * callback.
 *
 * Parameters:
 * - `seq` - the sequence number of the operation that caused the error
 * - `res` - the error code
 * - `message` - a description of the error
 *
 * Flags: G_SIGNAL_RUN_FIRST
 * \endparblock
 */

typedef struct _WpProxyPrivate WpProxyPrivate;
struct _WpProxyPrivate
{
  struct pw_proxy *pw_proxy;
  struct spa_hook listener;

  /* set when pw_proxy lives on the client context's connection, in which case
     it is owned by another thread; see WpClientContext */
  WpClientContext *client_ctx;
};

enum {
  PROP_0,
  PROP_BOUND_ID,
  PROP_PW_PROXY,
  PROP_CLIENT_CONTEXT,
  N_PROPS,
};

enum
{
  SIGNAL_PW_PROXY_CREATED,
  SIGNAL_PW_PROXY_DESTROYED,
  SIGNAL_BOUND,
  SIGNAL_ERROR,
  LAST_SIGNAL,
};

static GParamSpec *properties[N_PROPS] = { NULL, };
static guint signals[LAST_SIGNAL] = { 0 };

G_DEFINE_ABSTRACT_TYPE_WITH_PRIVATE (WpProxy, wp_proxy, WP_TYPE_OBJECT)

void
wp_proxy_lock (WpProxy * self)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  if (priv->client_ctx)
    wp_client_context_lock (priv->client_ctx);
}

void
wp_proxy_unlock (WpProxy * self)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  if (priv->client_ctx)
    wp_client_context_unlock (priv->client_ctx);
}

/*
 * The three handlers below always run on the main thread: either directly,
 * when the pw_proxy is on the core's own connection or when we caused the
 * event ourselves from this thread, or through the client context's queue.
 */

static void
on_proxy_destroyed (WpProxy * self)
{
  /* the activation callback, run by the abort below, can drop the last
     reference to the proxy */
  g_autoptr (WpProxy) ref = g_object_ref (self);

  wp_object_update_features (WP_OBJECT (self), 0, WP_PROXY_FEATURE_BOUND);

  wp_object_abort_activation_new_error (WP_OBJECT (self), WP_DOMAIN_LIBRARY,
      WP_LIBRARY_ERROR_OPERATION_FAILED, "PipeWire proxy destroyed");

  g_signal_emit (self, signals[SIGNAL_PW_PROXY_DESTROYED], 0);
}

static void
on_proxy_bound (WpProxy * self, guint32 global_id)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

  /* the proxy may have been destroyed while this event was queued */
  if (!priv->pw_proxy)
    return;

  wp_object_update_features (WP_OBJECT (self), WP_PROXY_FEATURE_BOUND, 0);
  g_signal_emit (self, signals[SIGNAL_BOUND], 0, global_id);
}

static void
on_proxy_error (WpProxy * self, gint seq, gint res, const gchar * message)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  g_autoptr (WpProxy) ref = NULL;

  /* abort the activation and destroy the proxy if it could not be bound */
  if (!wp_object_test_active_features (WP_OBJECT (self),
          WP_PROXY_FEATURE_BOUND)) {
    /* the activation callback, run by the abort below, can drop the last
       reference to the proxy */
    ref = g_object_ref (self);
    wp_object_abort_activation_new_error (WP_OBJECT (self), G_IO_ERROR,
        g_io_error_from_errno (-res), "%s", message);

    wp_proxy_lock (self);
    if (priv->pw_proxy)
      pw_proxy_destroy (priv->pw_proxy);
    wp_proxy_unlock (self);
  }

  g_signal_emit (self, signals[SIGNAL_ERROR], 0, seq, res, message);
}

/* marshalling of the above onto the main thread */

typedef struct {
  WpProxy *proxy;
  guint32 global_id;
  gint seq;
  gint res;
  gchar *message;
} ProxyEvent;

static void
proxy_event_free (gpointer data)
{
  ProxyEvent *e = data;
  g_clear_object (&e->proxy);
  g_free (e->message);
  g_free (e);
}

/*
 * TRUE if the event we are currently handling arrived on the client context's
 * loop thread, in which case it has to be handed over to the main thread.
 *
 * When the client context is in use but we are *not* on its thread, we are the
 * main thread having called into pw with the loop lock held (destroying the
 * proxy, typically). Running the handler directly then is both safe and
 * necessary: queueing would take a reference on an object that may well be in
 * its dispose() right now.
 */
static inline gboolean
proxy_event_needs_marshalling (WpProxy * self)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  return priv->client_ctx && wp_client_context_in_thread (priv->client_ctx);
}

static void
proxy_event_queue (WpProxy * self, WpClientContextFunc func, ProxyEvent * e)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  e->proxy = g_object_ref (self);
  wp_client_context_queue_in_main (priv->client_ctx, func, e, proxy_event_free);
}

static void
dispatch_destroyed (gpointer data)
{
  on_proxy_destroyed (((ProxyEvent *) data)->proxy);
}

static void
dispatch_bound (gpointer data)
{
  ProxyEvent *e = data;
  on_proxy_bound (e->proxy, e->global_id);
}

static void
dispatch_error (gpointer data)
{
  ProxyEvent *e = data;
  on_proxy_error (e->proxy, e->seq, e->res, e->message);
}

static void
proxy_event_destroy (void *data)
{
  WpProxy *self = WP_PROXY (data);
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

  wp_trace_object (self, "destroyed pw_proxy %p (%u)", priv->pw_proxy,
      pw_proxy_get_bound_id (priv->pw_proxy));

  /* the pw_proxy is gone as soon as this returns, so drop it here rather than
     on the main thread; the write is ordered by the loop lock */
  spa_hook_remove (&priv->listener);
  priv->pw_proxy = NULL;

  if (proxy_event_needs_marshalling (self))
    proxy_event_queue (self, dispatch_destroyed, g_new0 (ProxyEvent, 1));
  else
    on_proxy_destroyed (self);
}

static void
proxy_event_bound (void *data, uint32_t global_id)
{
  WpProxy *self = WP_PROXY (data);

  wp_trace_object (self, "bound to %u", global_id);

  if (proxy_event_needs_marshalling (self)) {
    ProxyEvent *e = g_new0 (ProxyEvent, 1);
    e->global_id = global_id;
    proxy_event_queue (self, dispatch_bound, e);
  } else {
    on_proxy_bound (self, global_id);
  }
}

static void
proxy_event_removed (void *data)
{
  WpProxy *self = WP_PROXY (data);
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

  wp_trace_object (self, "removed");

  /* a pw_proxy removed before it was bound will never be usable; bound ones
     are left to the registry, which notifies their removal first */
  g_return_if_fail (priv->pw_proxy);
  if (pw_proxy_get_bound_id (priv->pw_proxy) == SPA_ID_INVALID)
    pw_proxy_destroy (priv->pw_proxy);
}

static void
proxy_event_error (void *data, int seq, int res, const char *message)
{
  WpProxy *self = WP_PROXY (data);

  wp_trace_object (self, "error seq:%d res:%d (%s) %s",
      seq, res, spa_strerror(res), message);

  if (proxy_event_needs_marshalling (self)) {
    ProxyEvent *e = g_new0 (ProxyEvent, 1);
    e->seq = seq;
    e->res = res;
    e->message = g_strdup (message);
    proxy_event_queue (self, dispatch_error, e);
  } else {
    on_proxy_error (self, seq, res, message);
  }
}

static const struct pw_proxy_events proxy_events = {
  PW_VERSION_PROXY_EVENTS,
  .destroy = proxy_event_destroy,
  .bound = proxy_event_bound,
  .removed = proxy_event_removed,
  .error = proxy_event_error,
};

static void
wp_proxy_init (WpProxy * self)
{
}

static void
wp_proxy_dispose (GObject * object)
{
  WpProxy *self = WP_PROXY (object);
  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

  wp_proxy_lock (self);
  if (priv->pw_proxy)
    pw_proxy_destroy (priv->pw_proxy);
  wp_proxy_unlock (self);

  G_OBJECT_CLASS (wp_proxy_parent_class)->dispose (object);
}

static void
wp_proxy_finalize (GObject * object)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (WP_PROXY (object));

  /* released here rather than in dispose(), because subclasses destroy the
     object they exported in their own finalize() and need the lock for it */
  g_clear_object (&priv->client_ctx);

  G_OBJECT_CLASS (wp_proxy_parent_class)->finalize (object);
}

static void
wp_proxy_get_property (GObject * object, guint property_id, GValue * value,
    GParamSpec * pspec)
{
  WpProxy *self = WP_PROXY (object);

  switch (property_id) {
  case PROP_BOUND_ID:
    g_value_set_uint (value, wp_proxy_get_bound_id (self));
    break;
  case PROP_PW_PROXY:
    g_value_set_pointer (value, wp_proxy_get_pw_proxy (self));
    break;
  case PROP_CLIENT_CONTEXT:
    g_value_set_object (value, wp_proxy_get_client_context (self));
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_proxy_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpProxyPrivate *priv = wp_proxy_get_instance_private (WP_PROXY (object));

  switch (property_id) {
  case PROP_CLIENT_CONTEXT:
    priv->client_ctx = g_value_dup_object (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_proxy_deactivate (WpObject * object, WpObjectFeatures features)
{
  /* if not bound yet, the activation that created the pw_proxy was aborted */
  if ((features & WP_PROXY_FEATURE_BOUND) ||
      !wp_object_test_active_features (object, WP_PROXY_FEATURE_BOUND)) {
    WpProxy *self = WP_PROXY (object);
    WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

    wp_proxy_lock (self);
    if (priv->pw_proxy)
      pw_proxy_destroy (priv->pw_proxy);
    wp_proxy_unlock (self);

    wp_object_update_features (object, 0, WP_PROXY_FEATURE_BOUND);
  }
}

static void
wp_proxy_class_init (WpProxyClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpObjectClass *wpobject_class = (WpObjectClass *) klass;

  object_class->get_property = wp_proxy_get_property;
  object_class->set_property = wp_proxy_set_property;
  object_class->dispose = wp_proxy_dispose;
  object_class->finalize = wp_proxy_finalize;

  wpobject_class->deactivate = wp_proxy_deactivate;

  /* Install the properties */

  properties[PROP_BOUND_ID] = g_param_spec_uint ("bound-id", "bound-id",
      "The id that this object has on the registry", 0, G_MAXUINT, 0,
      G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  properties[PROP_PW_PROXY] = g_param_spec_pointer ("pw-proxy", "pw-proxy", "The struct pw_proxy *",
      G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  properties[PROP_CLIENT_CONTEXT] = g_param_spec_object ("client-context",
      "client-context", "The client context that the object lives in",
      WP_TYPE_CLIENT_CONTEXT,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);

  /* Signals */
  signals[SIGNAL_PW_PROXY_CREATED] = g_signal_new (
      "pw-proxy-created", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST,
      G_STRUCT_OFFSET (WpProxyClass, pw_proxy_created), NULL, NULL, NULL,
      G_TYPE_NONE, 1, G_TYPE_POINTER);

  signals[SIGNAL_PW_PROXY_DESTROYED] = g_signal_new (
      "pw-proxy-destroyed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST,
      G_STRUCT_OFFSET (WpProxyClass, pw_proxy_destroyed), NULL, NULL, NULL,
      G_TYPE_NONE, 0);

  signals[SIGNAL_BOUND] = g_signal_new (
      "bound", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST,
      G_STRUCT_OFFSET (WpProxyClass, bound), NULL, NULL, NULL,
      G_TYPE_NONE, 1, G_TYPE_UINT);

  signals[SIGNAL_ERROR] = g_signal_new (
      "error", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST,
      G_STRUCT_OFFSET (WpProxyClass, error), NULL, NULL, NULL,
      G_TYPE_NONE, 3, G_TYPE_INT, G_TYPE_INT, G_TYPE_STRING);
}

/*!
 * \brief Returns the proxy bound id.
 *
 * The bound id is the id that this object has on the
 * PipeWire registry (a.k.a. the global id). The object must have the
 * WP_PROXY_FEATURE_BOUND feature before this method can be called.
 *
 * \remarks Requires WP_PROXY_FEATURE_BOUND
 *
 * \ingroup wpproxy
 * \param self the proxy
 * \returns the bound id of this object
 */
guint32
wp_proxy_get_bound_id (WpProxy * self)
{
  guint32 id;

  g_return_val_if_fail (WP_IS_PROXY (self), 0);
  g_warn_if_fail (wp_object_get_active_features (WP_OBJECT (self)) &
      WP_PROXY_FEATURE_BOUND);

  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

  wp_proxy_lock (self);
  id = priv->pw_proxy ?
      pw_proxy_get_bound_id (priv->pw_proxy) : SPA_ID_INVALID;
  wp_proxy_unlock (self);

  return id;
}

/*!
 * \brief Gets the interface type of the proxied object
 * \ingroup wpproxy
 * \param self the proxy
 * \param version (out) (optional): the version of the interface
 * \returns the PipeWire type of the interface that is being proxied
 */
const gchar *
wp_proxy_get_interface_type (WpProxy * self, guint32 * version)
{
  g_return_val_if_fail (WP_IS_PROXY (self), NULL);

  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  const gchar *type = NULL;

  wp_proxy_lock (self);
  if (priv->pw_proxy)
    type = pw_proxy_get_type (priv->pw_proxy, version);
  wp_proxy_unlock (self);

  if (!type) {
    WpProxyClass *klass = WP_PROXY_GET_CLASS (self);
    if (version)
      *version = klass->pw_iface_version;
    type = klass->pw_iface_type;
  }
  return type;
}

/*!
 * \brief Gets the `pw_proxy` wrapped by this proxy object
 * \ingroup wpproxy
 * \param self the proxy
 * \returns a pointer to the underlying `pw_proxy` object
 */
struct pw_proxy *
wp_proxy_get_pw_proxy (WpProxy * self)
{
  g_return_val_if_fail (WP_IS_PROXY (self), NULL);

  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  return priv->pw_proxy;
}

/*!
 * \brief Private method to be used by subclasses to set the `pw_proxy` pointer
 * when it is available.
 *
 * This can be called only if there is no `pw_proxy` already set.
 * Takes ownership of \a proxy.
 *
 * \remarks If the proxy belongs to the client context (see the
 *   "client-context" property), this must be called with the client
 *   context locked, in the same locked section that created \a proxy, so that
 *   no event can be missed in between.
 *
 * \ingroup wpproxy
 */
void
wp_proxy_set_pw_proxy (WpProxy * self, struct pw_proxy * proxy)
{
  g_return_if_fail (WP_IS_PROXY (self));

  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);

  g_return_if_fail (proxy);

  g_return_if_fail (priv->pw_proxy == NULL);
  priv->pw_proxy = proxy;

  wp_proxy_lock (self);
  pw_proxy_add_listener (priv->pw_proxy, &priv->listener, &proxy_events,
      self);
  wp_proxy_unlock (self);

  /* inform subclasses and listeners */
  g_signal_emit (self, signals[SIGNAL_PW_PROXY_CREATED], 0, priv->pw_proxy);
}

/*
 * Returns the client context this proxy belongs to, or NULL. (transfer none)
 */
WpClientContext *
wp_proxy_get_client_context (WpProxy * self)
{
  g_return_val_if_fail (WP_IS_PROXY (self), NULL);

  WpProxyPrivate *priv = wp_proxy_get_instance_private (self);
  return priv->client_ctx;
}

/*
 * Returns the connection to export an object on: the one of the client context
 * this proxy belongs to, or else the one of \a core. (transfer none)
 */
struct pw_core *
wp_proxy_get_export_pw_core (WpProxy * self, WpCore * core)
{
  WpClientContext *ctx = wp_proxy_get_client_context (self);

  return ctx ? wp_context_get_pw_core (WP_CONTEXT (ctx)) :
      wp_connection_get_pw_core (wp_core_get_connection (core));
}
