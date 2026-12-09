/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "private/context.h"
#include "private/connection.h"
#include "core.h"
#include "error.h"
#include "log.h"

#include <pipewire/pipewire.h>
#include <pipewire/impl.h>
#include <pipewire/thread-loop.h>

#include <spa/support/cpu.h>
#include <spa/utils/result.h>

#include <errno.h>

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-context")

/*! \defgroup wpcontext WpContext */
/*!
 * \struct WpContext
 *
 * The base class of the contexts that WirePlumber runs PipeWire objects in. A
 * context wraps a `pw_context` that runs on a loop, owns a WpConnection that
 * connects it to the PipeWire server, and is associated with the
 * GMainContext of the core.
 *
 * \gproperties
 *
 * \gproperty{core, WpCore *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The core of the context}
 *
 * \gproperty{g-main-context, GMainContext *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The GMainContext of the core}
 *
 * \gproperty{spa-libs, WpSpaJson *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The "context.spa-libs" description of the pw_context}
 *
 * \gproperty{modules, WpSpaJson *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The "context.modules" description of the pw_context}
 *
 * \gproperty{properties, WpProperties *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The properties of the pw_context}
 */
typedef struct _WpContextPrivate WpContextPrivate;
struct _WpContextPrivate
{
  /* Props */
  GWeakRef core;
  GMainContext *g_main_context;
  WpSpaJson *spa_libs;
  WpSpaJson *modules;

  /* Props until they are handed over to the pw_context */
  WpProperties *properties;

  /* Info */
  struct pw_context *pw_context;
  WpConnection *connection;
};

enum {
  CONTEXT_PROP_0,
  CONTEXT_PROP_CORE,
  CONTEXT_PROP_G_MAIN_CONTEXT,
  CONTEXT_PROP_SPA_LIBS,
  CONTEXT_PROP_MODULES,
  CONTEXT_PROP_PROPERTIES,
  CONTEXT_N_PROPS,
};

static GParamSpec *context_props[CONTEXT_N_PROPS] = { NULL, };

G_DEFINE_ABSTRACT_TYPE_WITH_PRIVATE (WpContext, wp_context, G_TYPE_OBJECT)

static void
wp_context_init (WpContext * self)
{
  WpContextPrivate *priv = wp_context_get_instance_private (self);

  g_weak_ref_init (&priv->core, NULL);
}

static void
wp_context_constructed (GObject * object)
{
  WpContext *self = WP_CONTEXT (object);
  WpContextPrivate *priv = wp_context_get_instance_private (self);
  WpContextClass *klass = WP_CONTEXT_GET_CLASS (self);
  struct pw_loop *loop;
  struct pw_properties *props = NULL;
  g_autoptr (WpCore) core = NULL;

  G_OBJECT_CLASS (wp_context_parent_class)->constructed (object);

  /* get the pipewire loop */
  g_return_if_fail (klass->get_pw_loop);
  loop = klass->get_pw_loop (self);
  g_return_if_fail (loop);

  /* the properties are fully stored in the pw_context, no need to keep them */
  if (priv->properties)
    props = wp_properties_unref_and_take_pw_properties (
        g_steal_pointer (&priv->properties));

  /* create the pipewire context */
  priv->pw_context = pw_context_new (loop, g_steal_pointer (&props), 0);

  /* create the connection */
  core = g_weak_ref_get (&priv->core);
  priv->connection = wp_connection_new (core, self);
}

static void
wp_context_dispose (GObject * object)
{
  WpContextPrivate *priv =
      wp_context_get_instance_private (WP_CONTEXT (object));

  /* the connection needs the pw_context */
  if (priv->connection)
    wp_connection_disconnect (priv->connection);
  g_clear_object (&priv->connection);

  /* subclasses destroy the loop in finalize() */
  g_clear_pointer (&priv->pw_context, pw_context_destroy);

  G_OBJECT_CLASS (wp_context_parent_class)->dispose (object);
}

static void
wp_context_finalize (GObject * object)
{
  WpContextPrivate *priv =
      wp_context_get_instance_private (WP_CONTEXT (object));

  g_clear_pointer (&priv->spa_libs, wp_spa_json_unref);
  g_clear_pointer (&priv->modules, wp_spa_json_unref);
  g_clear_pointer (&priv->properties, wp_properties_unref);
  g_clear_pointer (&priv->g_main_context, g_main_context_unref);
  g_weak_ref_clear (&priv->core);

  G_OBJECT_CLASS (wp_context_parent_class)->finalize (object);
}

static void
wp_context_get_property (GObject * object, guint property_id,
    GValue * value, GParamSpec * pspec)
{
  WpContextPrivate *priv =
      wp_context_get_instance_private (WP_CONTEXT (object));

  switch (property_id) {
  case CONTEXT_PROP_CORE:
    g_value_take_object (value, g_weak_ref_get (&priv->core));
    break;
  case CONTEXT_PROP_G_MAIN_CONTEXT:
    g_value_set_boxed (value, priv->g_main_context);
    break;
  case CONTEXT_PROP_SPA_LIBS:
    g_value_set_boxed (value, priv->spa_libs);
    break;
  case CONTEXT_PROP_MODULES:
    g_value_set_boxed (value, priv->modules);
    break;
  case CONTEXT_PROP_PROPERTIES:
    g_value_take_boxed (value, priv->pw_context ?
        wp_context_get_properties (WP_CONTEXT (object)) : NULL);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_context_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpContextPrivate *priv =
      wp_context_get_instance_private (WP_CONTEXT (object));

  switch (property_id) {
  case CONTEXT_PROP_CORE:
    g_weak_ref_set (&priv->core, g_value_get_object (value));
    break;
  case CONTEXT_PROP_G_MAIN_CONTEXT:
    priv->g_main_context = g_value_dup_boxed (value);
    break;
  case CONTEXT_PROP_SPA_LIBS:
    priv->spa_libs = g_value_dup_boxed (value);
    break;
  case CONTEXT_PROP_MODULES:
    priv->modules = g_value_dup_boxed (value);
    break;
  case CONTEXT_PROP_PROPERTIES:
    priv->properties = g_value_dup_boxed (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_context_class_init (WpContextClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;

  object_class->constructed = wp_context_constructed;
  object_class->dispose = wp_context_dispose;
  object_class->finalize = wp_context_finalize;
  object_class->get_property = wp_context_get_property;
  object_class->set_property = wp_context_set_property;

  context_props[CONTEXT_PROP_CORE] = g_param_spec_object (
      "core", "core", "The core of the context", WP_TYPE_CORE,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  context_props[CONTEXT_PROP_G_MAIN_CONTEXT] = g_param_spec_boxed (
      "g-main-context", "g-main-context", "The GMainContext of the core",
      G_TYPE_MAIN_CONTEXT,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  context_props[CONTEXT_PROP_SPA_LIBS] = g_param_spec_boxed (
      "spa-libs", "spa-libs",
      "The \"context.spa-libs\" description of the pw_context",
      WP_TYPE_SPA_JSON,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  context_props[CONTEXT_PROP_MODULES] = g_param_spec_boxed (
      "modules", "modules",
      "The \"context.modules\" description of the pw_context",
      WP_TYPE_SPA_JSON,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  context_props[CONTEXT_PROP_PROPERTIES] = g_param_spec_boxed (
      "properties", "properties", "The properties of the pw_context",
      WP_TYPE_PROPERTIES,
      G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, CONTEXT_N_PROPS,
      context_props);
}

static gboolean
wp_context_load (WpContext * self, GError ** error)
{
  WpContextPrivate *priv = wp_context_get_instance_private (self);
  gint res;
  WpProperties *conf_wp;
  struct pw_properties *conf_pw;

  if (!priv->pw_context) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "failed to create the PipeWire context");
    return FALSE;
  }

  /* convert the sections into a pipewire-style conf dictionary */
  conf_wp = wp_properties_new_empty ();
  if (priv->spa_libs) {
    g_autofree gchar *js = wp_spa_json_parse_string (priv->spa_libs);
    wp_properties_set (conf_wp, "context.spa-libs", js);
  }
  if (priv->modules) {
    g_autofree gchar *js = wp_spa_json_parse_string (priv->modules);
    wp_properties_set (conf_wp, "context.modules", js);
  }
  conf_pw = wp_properties_unref_and_take_pw_properties (conf_wp);

  if (priv->spa_libs) {
    if ((res = pw_context_parse_conf_section (priv->pw_context, conf_pw,
                "context.spa-libs")) < 0)
      goto error;
    wp_info_object (self, "parsed %d context.spa-libs items", res);
  }

  if (priv->modules) {
    if ((res = pw_context_parse_conf_section (priv->pw_context, conf_pw,
                "context.modules")) < 0)
      goto error;
    wp_info_object (self, "parsed %d context.modules items", res);
  }

  pw_properties_free (conf_pw);
  return TRUE;

error:
  pw_properties_free (conf_pw);
  g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
      "failed to parse pw_context sections: %s", spa_strerror (res));
  return FALSE;
}

/*!
 * \brief Gets the GMainContext of the context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer none) (nullable): the GMainContext that is in
 *   use by this context for events
 */
GMainContext *
wp_context_get_g_main_context (WpContext * self)
{
  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (self);
  return priv->g_main_context;
}

/*!
 * \brief Gets the "context.spa-libs" description of the context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer none) (nullable): the "context.spa-libs" description of
 *   \a self
 */
WpSpaJson *
wp_context_get_spa_libs (WpContext * self)
{
  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (self);
  return priv->spa_libs;
}

/*!
 * \brief Gets the "context.modules" description of the context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer none) (nullable): the "context.modules" description of
 *   \a self
 */
WpSpaJson *
wp_context_get_modules (WpContext * self)
{
  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (self);
  return priv->modules;
}

/*!
 * \brief Gets the properties of the context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer full): the properties of \a self
 */
WpProperties *
wp_context_get_properties (WpContext * self)
{
  struct pw_context *pw_context;

  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  pw_context = wp_context_get_pw_context (self);
  g_return_val_if_fail (pw_context, NULL);

  return wp_properties_new_wrap (pw_context_get_properties (pw_context));
}

/*!
 * \brief Gets the internal PipeWire context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer none): the internal pw_context object
 */
struct pw_context *
wp_context_get_pw_context (WpContext * self)
{
  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (self);
  return priv->pw_context;
}

/*!
 * \brief Gets the virtual machine type of the context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer full) (nullable): a comma separated string with all the
 *   virtual machine types that this context matches, or NULL if the context is
 *   not running in a virtual machine. VM types that are not known to
 *   WirePlumber are reported as "unknown".
 */
gchar *
wp_context_get_vm_type (WpContext * self)
{
  struct pw_context *pw_context;
  const struct spa_support *support;
  uint32_t n_support;
  struct spa_cpu *spa_cpu;
  uint32_t vm_type;
  uint32_t matched = 0;
  gchar *res;
  gboolean first = TRUE;

  struct vm_type_info {
    uint32_t type;
    const gchar *name;
  };

  static struct vm_type_info vm_types[] = {
    {SPA_CPU_VM_OTHER, "other"},
    {SPA_CPU_VM_KVM, "kvm"},
    {SPA_CPU_VM_QEMU, "qemu"},
    {SPA_CPU_VM_BOCHS, "bochs"},
    {SPA_CPU_VM_XEN, "xen"},
    {SPA_CPU_VM_UML, "uml"},
    {SPA_CPU_VM_VMWARE, "vmware"},
    {SPA_CPU_VM_ORACLE, "oracle"},
    {SPA_CPU_VM_MICROSOFT, "microsoft"},
    {SPA_CPU_VM_ZVM, "zvm"},
    {SPA_CPU_VM_PARALLELS, "parallels"},
    {SPA_CPU_VM_BHYVE, "bhyve"},
    {SPA_CPU_VM_QNX, "qnx"},
    {SPA_CPU_VM_ACRN, "acrn"},
    {SPA_CPU_VM_POWERVM, "powervm"},
    {0, NULL},
  };

  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);
  pw_context = wp_context_get_pw_context (self);
  g_return_val_if_fail (pw_context, NULL);

  /* Get spa_cpu */
  support = pw_context_get_support (pw_context, &n_support);
  spa_cpu = spa_support_find (support, n_support, SPA_TYPE_INTERFACE_CPU);
  g_return_val_if_fail (spa_cpu, NULL);

  /* Just return NULL if CPU is not a VM */
  vm_type = spa_cpu_get_vm_type (spa_cpu);
  if (vm_type == SPA_CPU_VM_NONE)
    return NULL;

  /* Otherwise return a string with all matching VM types */
  res = g_strdup ("");
  for (guint i = 0; vm_types[i].name; i++) {
    if (vm_type & vm_types[i].type) {
      matched |= vm_types[i].type;
      gchar *tmp = g_strdup_printf ("%s%s%s", res, first ? "": ",",
          vm_types[i].name);
      g_free (res);
      res = tmp;
      first = FALSE;
    }
  }

  /* Some VM types were not in the table above */
  if (matched != vm_type) {
    gchar *tmp = g_strdup_printf ("%s%sunknown", res, first ? "": ",");
    g_free (res);
    res = tmp;
  }

  return res;
}

/*!
 * \brief Adds an idle callback to be called in the same GMainContext as the
 * one used by this context.
 *
 * This is essentially the same as g_idle_add_full(), but it adds the created
 * GSource on the GMainContext used by this context instead of the default
 * context.
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \param source (out) (optional): the source
 * \param function (scope notified)(closure data)(destroy destroy): the function to call
 * \param data data to pass to \a function
 * \param destroy (nullable): a function to destroy \a data
 */
void
wp_context_idle_add (WpContext * self, GSource **source,
    GSourceFunc function,
    gpointer data, GDestroyNotify destroy)
{
  g_autoptr (GSource) s = NULL;

  g_return_if_fail (WP_IS_CONTEXT (self));

  s = g_idle_source_new ();
  g_source_set_callback (s, function, data, destroy);
  g_source_attach (s, wp_context_get_g_main_context (self));

  if (source)
    *source = g_source_ref (s);
}

/*!
 * \brief Adds an idle callback to be called in the same GMainContext as
 * the one used by this context.
 *
 * This is the same as wp_context_idle_add(), but it allows you to specify
 * a GClosure instead of a C callback.
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \param source (out) (optional): the source
 * \param closure the closure to invoke
 */
void
wp_context_idle_add_closure (WpContext * self, GSource **source,
    GClosure * closure)
{
  g_autoptr (GSource) s = NULL;

  g_return_if_fail (WP_IS_CONTEXT (self));
  g_return_if_fail (closure != NULL);

  s = g_idle_source_new ();
  g_source_set_closure (s, closure);
  g_source_attach (s, wp_context_get_g_main_context (self));

  if (source)
    *source = g_source_ref (s);
}

/*!
 * \brief Adds a timeout callback to be called at regular intervals in the same
 * GMainContext as the one used by this context.
 *
 * The function is called repeatedly until it returns FALSE, at which point
 * the timeout is automatically destroyed and the function will not be called
 * again. The first call to the function will be at the end of the first
 * interval.
 *
 * This is essentially the same as g_timeout_add_full(), but it adds
 * the created GSource on the GMainContext used by this context instead of the
 * default context.
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \param source (out) (optional): the source
 * \param timeout_ms the timeout in milliseconds
 * \param function (scope notified)(closure data)(destroy destroy): the function to call
 * \param data data to pass to \a function
 * \param destroy (nullable): a function to destroy \a data
 */
void
wp_context_timeout_add (WpContext * self, GSource **source,
    guint timeout_ms,
    GSourceFunc function, gpointer data, GDestroyNotify destroy)
{
  g_autoptr (GSource) s = NULL;

  g_return_if_fail (WP_IS_CONTEXT (self));

  s = g_timeout_source_new (timeout_ms);
  g_source_set_callback (s, function, data, destroy);
  g_source_attach (s, wp_context_get_g_main_context (self));

  if (source)
    *source = g_source_ref (s);
}

/*!
 * \brief Adds a timeout callback to be called at regular intervals in the same
 * GMainContext as the one used by this context.
 *
 * This is the same as wp_context_timeout_add(), but it allows you to
 * specify a GClosure instead of a C callback.
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \param source (out) (optional): the source
 * \param timeout_ms the timeout in milliseconds
 * \param closure the closure to invoke
 */
void
wp_context_timeout_add_closure (WpContext * self, GSource **source,
    guint timeout_ms, GClosure * closure)
{
  g_autoptr (GSource) s = NULL;

  g_return_if_fail (WP_IS_CONTEXT (self));
  g_return_if_fail (closure != NULL);

  s = g_timeout_source_new (timeout_ms);
  g_source_set_closure (s, closure);
  g_source_attach (s, wp_context_get_g_main_context (self));

  if (source)
    *source = g_source_ref (s);
}

/*!
 * \brief Gets the connection of the context to PipeWire
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer none) (nullable): the internal pw_core object, or NULL if
 *   the context is not connected to PipeWire
 */
struct pw_core *
wp_context_get_pw_core (WpContext * self)
{
  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (self);
  return priv->connection ? wp_connection_get_pw_core (priv->connection) : NULL;
}

/*!
 * \brief Gets the core of the context
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer full) (nullable): the core of \a self, or NULL if that
 *   core is gone
 */
WpCore *
wp_context_get_core (WpContext * self)
{
  g_return_val_if_fail (WP_IS_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (self);
  return g_weak_ref_get (&priv->core);
}


/* WpMainContext */

/* Integration between the PipeWire main loop and GMainLoop */
#define WP_LOOP_SOURCE(x) ((WpLoopSource *) x)

typedef struct _WpLoopSource WpLoopSource;
struct _WpLoopSource
{
  GSource parent;
  struct pw_loop *loop;
  gboolean entered;
};

static gboolean
wp_loop_source_dispatch (GSource * s, GSourceFunc callback, gpointer user_data)
{
  WpLoopSource *ls = WP_LOOP_SOURCE (s);
  int result;

  if (!ls->entered) {
    wp_trace_boxed (G_TYPE_SOURCE, s, "entering pw main loop");
    pw_loop_enter (ls->loop);
    ls->entered = TRUE;
    g_source_set_ready_time (s, -1);
  }

  result = pw_loop_iterate (ls->loop, 0);

  if (G_UNLIKELY (result < 0))
    wp_warning_boxed (G_TYPE_SOURCE, s,
        "pw_loop_iterate failed: %s", spa_strerror (result));

  return G_SOURCE_CONTINUE;
}

static void
wp_loop_source_finalize (GSource * s)
{
  WpLoopSource *ls = WP_LOOP_SOURCE (s);

  wp_trace_boxed (G_TYPE_SOURCE, s, "finalize loop source");

  /* Source should be left from the thread it was entered from.
   *
   * This puts additional restrictions to upper layers on how WpLoopSource (and
   * WpMainContext) can be used: they must be finalized from the GMainContext
   * thread.
   */
  if (ls->entered) {
    wp_trace_boxed (G_TYPE_SOURCE, s, "leaving pw main loop");
    pw_loop_leave (ls->loop);
  }

  pw_loop_destroy (ls->loop);
}

static GSourceFuncs source_funcs = {
  NULL,
  NULL,
  wp_loop_source_dispatch,
  wp_loop_source_finalize
};

static GSource *
wp_loop_source_new (void)
{
  GSource *s = g_source_new (&source_funcs, sizeof (WpLoopSource));
  WP_LOOP_SOURCE(s)->loop = pw_loop_new (NULL);

  g_source_add_unix_fd (s,
      pw_loop_get_fd (WP_LOOP_SOURCE(s)->loop),
      G_IO_IN | G_IO_ERR | G_IO_HUP);

  /* dispatch immediately to enter the loop */
  g_source_set_ready_time (s, 0);

  return (GSource *) s;
}

/*!
 * \struct WpMainContext
 *
 * The context wraps a `pw_context` and glues the PipeWire library's event loop
 * system with GMainLoop. It owns the WpConnection that connects it to the PipeWire
 * server. It is created by wp_core_new().
 */
struct _WpMainContext
{
  WpContext parent;

  /* main loop integration */
  GSource *loop_source;
};

G_DEFINE_TYPE (WpMainContext, wp_main_context, WP_TYPE_CONTEXT)

static void
wp_main_context_init (WpMainContext * self)
{
}

static struct pw_loop *
wp_main_context_get_pw_loop (WpContext * ctx)
{
  return WP_LOOP_SOURCE (WP_MAIN_CONTEXT (ctx)->loop_source)->loop;
}

static void
wp_main_context_constructed (GObject *object)
{
  WpMainContext *self = WP_MAIN_CONTEXT (object);
  g_autoptr (GError) error = NULL;

  self->loop_source = wp_loop_source_new ();

  /* this creates the pw_context */
  G_OBJECT_CLASS (wp_main_context_parent_class)->constructed (object);

  if (!wp_context_load (WP_CONTEXT (self), &error))
    wp_critical_object (self, "%s", error->message);

  /* Start source */
  g_source_attach (self->loop_source,
      wp_context_get_g_main_context (WP_CONTEXT (self)));
}

static void
wp_main_context_finalize (GObject * obj)
{
  WpMainContext *self = WP_MAIN_CONTEXT (obj);

  if (self->loop_source)
    g_source_destroy (self->loop_source);
  g_clear_pointer (&self->loop_source, g_source_unref);

  G_OBJECT_CLASS (wp_main_context_parent_class)->finalize (obj);
}

static void
wp_main_context_class_init (WpMainContextClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpContextClass *context_class = (WpContextClass *) klass;

  context_class->get_pw_loop = wp_main_context_get_pw_loop;

  object_class->constructed = wp_main_context_constructed;
  object_class->finalize = wp_main_context_finalize;
}

/* Created by the core; g_main_context is (transfer none) and the other
   arguments are (transfer full), all of them (nullable) */
WpMainContext *
wp_main_context_new (WpCore * core, GMainContext * g_main_context,
    WpProperties * properties, WpSpaJson * spa_libs, WpSpaJson * modules)
{
  g_autoptr (WpProperties) props = properties;
  g_autoptr (WpSpaJson) sl = spa_libs;
  g_autoptr (WpSpaJson) m = modules;

  return g_object_new (WP_TYPE_MAIN_CONTEXT,
      "core", core,
      "g-main-context", g_main_context,
      "spa-libs", sl,
      "modules", m,
      "properties", props,
      NULL);
}

/*!
 * \brief Gets the connection of the context to PipeWire
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param self the context
 * \returns (transfer none): the connection of \a self
 */
WpConnection *
wp_main_context_get_connection (WpMainContext * self)
{
  g_return_val_if_fail (WP_IS_MAIN_CONTEXT (self), NULL);

  WpContextPrivate *priv = wp_context_get_instance_private (WP_CONTEXT (self));
  return priv->connection;
}


/* WpClientContext */

/* main thread queue, see wp_client_context_queue_in_main() */

typedef struct {
  WpClientContextFunc callback;
  gpointer data;
  GDestroyNotify destroy;
} QueueItem;

static void
queue_item_free (QueueItem * item)
{
  if (item->destroy)
    item->destroy (item->data);
  g_free (item);
}

/*!
 * \struct WpClientContext
 *
 * The client context is a secondary context that runs a `pw_context` on its own
 * `pw_thread_loop`, with its own connection to PipeWire. It is created and
 * started by the "client-context" built-in plugin, and wp_client_context_find()
 * returns it, or NULL if it does not exist.
 *
 * When it exists, it hosts every PipeWire object that WirePlumber implements
 * in-process: PipeWire modules loaded with WpImplModule, nodes created with
 * WpImplNode and SPA devices wrapped by WpSpaDevice. Otherwise, these objects
 * live in the WpMainContext.
 *
 * The purpose is isolation: the GMainContext of the core also dispatches the
 * event dispatcher, whose hooks are Lua scripts that can run for an arbitrarily
 * long time, and GSource priorities do not preempt, so anything sharing that
 * loop stalls for as long as a hook runs. Media objects cannot afford that.
 *
 * \b Threading
 *
 * All the GObjects remain owned by the thread that runs the GMainContext of the
 * core (the main thread), so their API does not change. The `pw_context` and
 * the `pw_core` of the client context, and everything that lives on them, are
 * owned by the loop thread instead:
 *  * the objects returned by wp_context_get_pw_context() and
 *    wp_context_get_pw_core() on a client context must not be used from the main
 *    thread
 *  * WirePlumber hands events that arrive on the loop thread over to the main
 *    thread, in order, so signals are always emitted on the main thread
 */
struct _WpClientContext
{
  WpContext parent;

  struct pw_thread_loop *thread_loop;

  /* calls to run on the loop thread, protected by thread_queue_lock; an
     event source runs them once the loop's current callback has returned */
  GMutex thread_queue_lock;
  GQueue thread_queue;
  struct spa_source *thread_queue_event;

  /* queue of calls to be dispatched on the main thread;
     protected by queue_lock, which may be taken from any thread */
  GMutex queue_lock;
  GQueue queue;
  GSource *queue_source;
  gboolean stopping;

  /* modified on the main thread only */
  gint started;
  gboolean modules_loaded;
};


G_DEFINE_TYPE (WpClientContext, wp_client_context, WP_TYPE_CONTEXT)

typedef struct {
  GSource parent;
  WpClientContext *self;
} QueueSource;

static gboolean
queue_source_has_items (QueueSource * qs)
{
  WpClientContext *self = qs->self;
  gboolean ready;

  g_mutex_lock (&self->queue_lock);
  ready = !g_queue_is_empty (&self->queue);
  g_mutex_unlock (&self->queue_lock);

  return ready;
}

static gboolean
queue_source_prepare (GSource * s, gint * timeout)
{
  *timeout = -1;
  return queue_source_has_items ((QueueSource *) s);
}

static gboolean
queue_source_check (GSource * s)
{
  return queue_source_has_items ((QueueSource *) s);
}

static gboolean
queue_source_dispatch (GSource * s, GSourceFunc callback, gpointer user_data)
{
  WpClientContext *self = ((QueueSource *) s)->self;
  QueueItem *item;

  /* dispatch a single item, so that other sources get a chance to run
     in between; if there are more, prepare() will return TRUE again */
  g_mutex_lock (&self->queue_lock);
  item = g_queue_pop_head (&self->queue);
  g_mutex_unlock (&self->queue_lock);

  if (item) {
    item->callback (item->data);
    queue_item_free (item);
  }

  return G_SOURCE_CONTINUE;
}

static GSourceFuncs queue_source_funcs = {
  queue_source_prepare,
  queue_source_check,
  queue_source_dispatch,
  NULL
};

/* loop thread queue, see wp_client_context_queue_in_thread() */

typedef struct {
  WpClientContextFunc callback;
  gpointer data;
} ThreadQueueItem;

static gboolean
thread_queue_run_one (WpClientContext * self)
{
  ThreadQueueItem *item;

  g_mutex_lock (&self->thread_queue_lock);
  item = g_queue_pop_head (&self->thread_queue);
  g_mutex_unlock (&self->thread_queue_lock);

  if (!item)
    return FALSE;

  item->callback (item->data);
  g_free (item);
  return TRUE;
}

static void
on_thread_queue_event (void *data, uint64_t count)
{
  WpClientContext *self = data;
  while (thread_queue_run_one (self));
}

/* Queues \a callback to run on the loop thread at the top level of the loop
   iteration; unlike pw_loop_invoke(), it never runs nested in another callback
   that makes an invoke on the loop thread */
static void
wp_client_context_queue_in_thread (WpClientContext * self,
    WpClientContextFunc callback, gpointer data)
{
  ThreadQueueItem *item = g_new0 (ThreadQueueItem, 1);

  item->callback = callback;
  item->data = data;

  g_mutex_lock (&self->thread_queue_lock);
  g_queue_push_tail (&self->thread_queue, item);
  g_mutex_unlock (&self->thread_queue_lock);

  pw_loop_signal_event (pw_thread_loop_get_loop (self->thread_loop),
      self->thread_queue_event);
}

static void
on_connection_disconnected (WpConnection * connection, WpClientContext * self)
{
  wp_warning_object (self, "client context connection lost");
}

struct start_data {
  struct pw_thread_loop *thread_loop;
  gboolean started;
};

static void
on_loop_started (void *data, uint64_t count)
{
  struct start_data *d = data;
  d->started = TRUE;
  pw_thread_loop_signal (d->thread_loop, false);
}

/*
 * Starts the loop thread and waits until it runs the loop. Until then, the
 * loop is not bound to any thread and invokes on it run on the calling thread
 * instead of on the loop thread.
 */
static int
start_loop_thread (WpClientContext * self)
{
  struct pw_loop *loop = pw_thread_loop_get_loop (self->thread_loop);
  struct start_data d = { .thread_loop = self->thread_loop, .started = FALSE };
  struct spa_source *source;
  int res;

  /* the event is only dispatched from within the loop thread's iteration */
  source = pw_loop_add_event (loop, on_loop_started, &d);
  if (!source)
    return -errno;
  pw_loop_signal_event (loop, source);

  pw_thread_loop_lock (self->thread_loop);
  res = pw_thread_loop_start (self->thread_loop);
  if (res >= 0) {
    while (!d.started)
      pw_thread_loop_wait (self->thread_loop);
  }
  pw_loop_destroy_source (loop, source);
  pw_thread_loop_unlock (self->thread_loop);

  return res;
}

/* The context only runs after wp_client_context_start(), which also loads the
   modules, and is only used for local objects after it is registered on the
   core; g_main_context is (transfer none) and the other arguments are
   (transfer full), all of them (nullable) */
WpClientContext *
wp_client_context_new (WpCore * core, GMainContext * g_main_context,
    WpProperties * properties, WpSpaJson * spa_libs, WpSpaJson * modules)
{
  g_autoptr (WpProperties) props = properties;
  g_autoptr (WpSpaJson) sl = spa_libs;
  g_autoptr (WpSpaJson) m = modules;

  return g_object_new (WP_TYPE_CLIENT_CONTEXT,
      "core", core,
      "g-main-context", g_main_context,
      "spa-libs", sl,
      "modules", m,
      "properties", props,
      NULL);
}

/* Must be called from the main thread; the PipeWire modules are only loaded
   the first time, and it does nothing if the context is already started */
gboolean
wp_client_context_start (WpClientContext * self, GError ** error)
{
  WpContextPrivate *priv;

  g_return_val_if_fail (WP_IS_CLIENT_CONTEXT (self), FALSE);

  priv = wp_context_get_instance_private (WP_CONTEXT (self));

  if (g_atomic_int_get (&self->started))
    return TRUE;

  if (!self->thread_loop || !self->thread_queue_event) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "failed to get the client context thread loop");
    return FALSE;
  }

  if (!wp_context_get_pw_context (WP_CONTEXT (self))) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "failed to get the client pw_context");
    return FALSE;
  }

  /* Everything below runs before the loop thread is started,
     so no locking is needed yet */

  if (!self->modules_loaded) {
    if (!wp_context_load (WP_CONTEXT (self), error))
      return FALSE;
    self->modules_loaded = TRUE;
  }

  if (!wp_connection_connect (priv->connection, -1)) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_SERVICE_UNAVAILABLE,
        "failed to connect the client context to PipeWire: %s",
        g_strerror (errno));
    return FALSE;
  }

  g_mutex_lock (&self->queue_lock);
  self->stopping = FALSE;
  g_mutex_unlock (&self->queue_lock);

  if (start_loop_thread (self) < 0) {
    wp_client_context_stop (self);
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "failed to start the client context thread loop");
    return FALSE;
  }

  g_atomic_int_set (&self->started, TRUE);
  wp_info_object (self, "client context started");
  return TRUE;
}

static void
wp_client_context_stop_queue (WpClientContext * self)
{
  QueueItem *item;

  g_mutex_lock (&self->queue_lock);
  self->stopping = TRUE;
  g_mutex_unlock (&self->queue_lock);

  while ((item = g_queue_pop_head (&self->queue)))
    queue_item_free (item);
}

/* Must be called from the main thread; queued callbacks are dropped and the
   context can be started again afterwards */
void
wp_client_context_stop (WpClientContext * self)
{
  WpContextPrivate *priv;

  g_return_if_fail (WP_IS_CLIENT_CONTEXT (self));

  priv = wp_context_get_instance_private (WP_CONTEXT (self));

  /* stop the loop thread first; from here on, nothing can be queued anymore
     and no pw/spa callback can run */
  if (self->thread_loop)
    pw_thread_loop_stop (self->thread_loop);
  g_atomic_int_set (&self->started, FALSE);

  /* run any pending calls */
  while (thread_queue_run_one (self));

  /* only the main thread writes stopping, so it can be read without the lock */
  if (!self->stopping)
    wp_client_context_stop_queue (self);

  if (priv->connection)
    wp_connection_disconnect (priv->connection);

  wp_info_object (self, "client context stopped");
}

void
wp_client_context_lock (WpClientContext * self)
{
  g_return_if_fail (WP_IS_CLIENT_CONTEXT (self));
  pw_thread_loop_lock (self->thread_loop);
}

void
wp_client_context_unlock (WpClientContext * self)
{
  g_return_if_fail (WP_IS_CLIENT_CONTEXT (self));
  pw_thread_loop_unlock (self->thread_loop);
}

gboolean
wp_client_context_in_thread (WpClientContext * self)
{
  g_return_val_if_fail (WP_IS_CLIENT_CONTEXT (self), FALSE);
  return pw_thread_loop_in_thread (self->thread_loop);
}

typedef struct {
  WpClientContextFunc callback;
  gpointer data;
  GMutex lock;
  GCond cond;
  gboolean done;
} RunInThreadSyncData;

static void
do_run_in_thread_sync (gpointer data)
{
  RunInThreadSyncData *d = data;

  d->callback (d->data);

  g_mutex_lock (&d->lock);
  d->done = TRUE;
  g_cond_signal (&d->cond);
  g_mutex_unlock (&d->lock);
}

void
wp_client_context_run_in_thread_sync (WpClientContext * self,
    WpClientContextFunc callback, gpointer data)
{
  RunInThreadSyncData d = { .callback = callback, .data = data, .done = FALSE };

  g_return_if_fail (WP_IS_CLIENT_CONTEXT (self));
  g_return_if_fail (callback);

  /* a stopped context has no thread to run callback or to race with */
  if (!g_atomic_int_get (&self->started) ||
      pw_thread_loop_in_thread (self->thread_loop)) {
    callback (data);
    return;
  }

  g_mutex_init (&d.lock);
  g_cond_init (&d.cond);

  wp_client_context_queue_in_thread (self, do_run_in_thread_sync, &d);

  g_mutex_lock (&d.lock);
  while (!d.done)
    g_cond_wait (&d.cond, &d.lock);
  g_mutex_unlock (&d.lock);

  g_cond_clear (&d.cond);
  g_mutex_clear (&d.lock);
}

typedef struct {
  WpClientContextFunc callback;
  gpointer data;
  gboolean returned;
} RunInThreadData;

static void
run_in_thread_return (gpointer data)
{
  GTask *task = data;
  RunInThreadData *d = g_task_get_task_data (task);

  d->returned = TRUE;
  g_task_return_boolean (task, TRUE);
}

static void
run_in_thread_unref (gpointer data)
{
  GTask *task = data;
  RunInThreadData *d = g_task_get_task_data (task);

  /* the queue dropped the result before it could be returned */
  if (!d->returned)
    g_task_return_new_error (task, WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_OPERATION_FAILED,
        "the client context stopped before the result was handed back");
  g_object_unref (task);
}

static void
do_run_in_thread (gpointer data)
{
  GTask *task = data;
  RunInThreadData *d = g_task_get_task_data (task);

  d->callback (d->data);
  wp_client_context_queue_in_main (g_task_get_source_object (task),
      run_in_thread_return, task, run_in_thread_unref);
}

/* Runs \a callback on the loop thread without waiting for it, and then
   \a ready_callback on the main thread; \a ready_callback is always called,
   and \a data must stay valid until then. If the context is not running,
   \a callback runs right away on this thread */
void
wp_client_context_run_in_thread (WpClientContext * self,
    WpClientContextFunc callback, gpointer data,
    GAsyncReadyCallback ready_callback, gpointer ready_data)
{
  GTask *task;
  RunInThreadData *d;

  g_return_if_fail (WP_IS_CLIENT_CONTEXT (self));
  g_return_if_fail (callback);

  task = g_task_new (self, NULL, ready_callback, ready_data);
  g_task_set_source_tag (task, wp_client_context_run_in_thread);

  d = g_new0 (RunInThreadData, 1);
  d->callback = callback;
  d->data = data;
  g_task_set_task_data (task, d, g_free);

  if (!g_atomic_int_get (&self->started) ||
      pw_thread_loop_in_thread (self->thread_loop)) {
    callback (data);
    d->returned = TRUE;
    g_task_return_boolean (task, TRUE);
    g_object_unref (task);
    return;
  }

  wp_client_context_queue_in_thread (self, do_run_in_thread, task);
}

gboolean
wp_client_context_run_in_thread_finish (WpClientContext * self,
    GAsyncResult * res, GError ** error)
{
  g_return_val_if_fail (WP_IS_CLIENT_CONTEXT (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (res, self), FALSE);
  g_return_val_if_fail (g_async_result_is_tagged (res,
      wp_client_context_run_in_thread), FALSE);

  return g_task_propagate_boolean (G_TASK (res), error);
}

void
wp_client_context_queue_in_main (WpClientContext * self,
    WpClientContextFunc callback, gpointer data, GDestroyNotify destroy)
{
  QueueItem *item;

  g_return_if_fail (WP_IS_CLIENT_CONTEXT (self));
  g_return_if_fail (callback);

  item = g_new0 (QueueItem, 1);
  item->callback = callback;
  item->data = data;
  item->destroy = destroy;

  g_mutex_lock (&self->queue_lock);
  if (G_UNLIKELY (self->stopping)) {
    g_mutex_unlock (&self->queue_lock);
    queue_item_free (item);
    return;
  }
  g_queue_push_tail (&self->queue, item);
  g_mutex_unlock (&self->queue_lock);

  g_main_context_wakeup (wp_context_get_g_main_context (WP_CONTEXT (self)));
}

static struct pw_loop *
wp_client_context_get_pw_loop (WpContext * ctx)
{
  WpClientContext *self = WP_CLIENT_CONTEXT (ctx);
  return self->thread_loop ? pw_thread_loop_get_loop (self->thread_loop) : NULL;
}

static void
wp_client_context_init (WpClientContext * self)
{
  g_mutex_init (&self->thread_queue_lock);
  g_queue_init (&self->thread_queue);
  g_mutex_init (&self->queue_lock);
  g_queue_init (&self->queue);
  self->stopping = TRUE;
}

static void
wp_client_context_constructed (GObject * object)
{
  WpClientContext *self = WP_CLIENT_CONTEXT (object);
  WpContextPrivate *priv;

  /* wp_client_context_start() reports the error if this fails */
  self->thread_loop = pw_thread_loop_new ("wp-client", NULL);

  /* the loop thread is not running yet, so this needs no locking */
  if (self->thread_loop)
    self->thread_queue_event = pw_loop_add_event (
        pw_thread_loop_get_loop (self->thread_loop), on_thread_queue_event,
        self);

  /* this creates the pw_context and the core connection */
  G_OBJECT_CLASS (wp_client_context_parent_class)->constructed (object);

  /* it only dispatches while the context is started, because the queue is
     empty otherwise */
  self->queue_source = g_source_new (&queue_source_funcs, sizeof (QueueSource));
  ((QueueSource *) self->queue_source)->self = self;
  g_source_set_priority (self->queue_source, G_PRIORITY_DEFAULT);
  g_source_attach (self->queue_source,
      wp_context_get_g_main_context (WP_CONTEXT (self)));

  priv = wp_context_get_instance_private (WP_CONTEXT (self));
  if (priv->connection)
    g_signal_connect (priv->connection, "disconnected",
        G_CALLBACK (on_connection_disconnected), self);
}

static void
wp_client_context_dispose (GObject * object)
{
  WpClientContext *self = WP_CLIENT_CONTEXT (object);

  wp_client_context_stop (self);

  /* the source points to self without holding a reference */
  if (self->queue_source) {
    g_source_destroy (self->queue_source);
    g_clear_pointer (&self->queue_source, g_source_unref);
  }

  G_OBJECT_CLASS (wp_client_context_parent_class)->dispose (object);
}

static void
wp_client_context_finalize (GObject * object)
{
  WpClientContext *self = WP_CLIENT_CONTEXT (object);

  if (self->thread_queue_event)
    pw_loop_destroy_source (pw_thread_loop_get_loop (self->thread_loop),
        self->thread_queue_event);

  g_clear_pointer (&self->thread_loop, pw_thread_loop_destroy);
  g_mutex_clear (&self->thread_queue_lock);
  g_mutex_clear (&self->queue_lock);

  G_OBJECT_CLASS (wp_client_context_parent_class)->finalize (object);
}

static void
wp_client_context_class_init (WpClientContextClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpContextClass *context_class = (WpContextClass *) klass;

  object_class->constructed = wp_client_context_constructed;
  object_class->dispose = wp_client_context_dispose;
  object_class->finalize = wp_client_context_finalize;

  context_class->get_pw_loop = wp_client_context_get_pw_loop;
}

/* WpClientContextProvider */

/* The "client-context" built-in plugin, which creates and starts the
   WpClientContext of the core and exposes it in its "client-context"
   property */

struct _WpClientContextProvider
{
  WpPlugin parent;

  WpClientContext *ctx;
};

enum {
  PROVIDER_PROP_0,
  PROVIDER_PROP_CLIENT_CONTEXT,
};

G_DEFINE_TYPE (WpClientContextProvider, wp_client_context_provider,
    WP_TYPE_PLUGIN)

static void
wp_client_context_provider_init (WpClientContextProvider * self)
{
}

static void
wp_client_context_provider_get_property (GObject * object, guint property_id,
    GValue * value, GParamSpec * pspec)
{
  WpClientContextProvider *self = WP_CLIENT_CONTEXT_PROVIDER (object);

  switch (property_id) {
  case PROVIDER_PROP_CLIENT_CONTEXT:
    g_value_set_object (value, self->ctx);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

/* Builds the properties of a client context from those of the main core's
   connection and the "context.properties" of the plugin's "arguments" */
static WpProperties *
build_client_context_properties_from_args (WpCore * core, WpSpaJson * args)
{
  g_autoptr (WpProperties) props = wp_connection_get_properties (
      wp_core_get_connection (core));

  /* we are going to modify these */
  props = wp_properties_ensure_unique_owner (g_steal_pointer (&props));

  /* properties that describe the main core's connection specifically */
  wp_properties_set (props, PW_KEY_CORE_NAME, NULL);

  /* mark this connection, so that it can be told apart in pw-cli & friends */
  wp_properties_set (props, "wireplumber.client-context", "true");
  {
    const gchar *app_name = wp_properties_get (props, PW_KEY_APP_NAME);
    g_autofree gchar *name = g_strdup_printf ("%s [client]",
        app_name ? app_name : "WirePlumber");
    wp_properties_set (props, PW_KEY_APP_NAME, name);
  }

  /* This context is configured entirely from its "spa-libs" and "modules",
     so keep pw_context_new() from loading pipewire's client.conf on top of
     that.
     "null" is pipewire's documented way to disable loading a .conf file;
     allow-empty then silences the warning about the (still empty at that
     point) context.modules section. */
  wp_properties_set (props, PW_KEY_CONFIG_NAME, "null");
  wp_properties_set (props, "context.modules.allow-empty", "true");

  if (args) {
    g_autoptr (WpSpaJson) j = NULL;
    if (wp_spa_json_object_get (args, "context.properties", "J", &j, NULL))
      wp_properties_update_from_json (props, j);
  }

  return g_steal_pointer (&props);
}

static void
wp_client_context_provider_enable (WpPlugin * plugin,
    WpTransition * transition)
{
  WpClientContextProvider *self = WP_CLIENT_CONTEXT_PROVIDER (plugin);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));
  WpSpaJson *args = wp_plugin_get_arguments (plugin);
  g_autoptr (GError) error = NULL;
  g_autoptr (WpClientContext) ctx = NULL;
  WpContext *main_ctx = WP_CONTEXT (wp_core_get_main_context (core));
  WpSpaJson *spa_libs = NULL;
  WpSpaJson *modules = NULL;

  wp_info_object (core, "starting the client context...");

  if (args) {
    wp_spa_json_object_get (args, "context.spa-libs", "J", &spa_libs, NULL);
    wp_spa_json_object_get (args, "context.modules", "J", &modules, NULL);
  }

  /* fall back to the ones of the main context, if any */
  if (!spa_libs && wp_context_get_spa_libs (main_ctx))
    spa_libs = wp_spa_json_ref (wp_context_get_spa_libs (main_ctx));
  if (!modules && wp_context_get_modules (main_ctx))
    modules = wp_spa_json_ref (wp_context_get_modules (main_ctx));

  ctx = wp_client_context_new (core, wp_context_get_g_main_context (main_ctx),
      build_client_context_properties_from_args (core, args),
      spa_libs, modules);
  if (!wp_client_context_start (ctx, &error)) {
    wp_transition_return_error (transition, g_steal_pointer (&error));
    return;
  }

  self->ctx = g_steal_pointer (&ctx);

  wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
}

static void
wp_client_context_provider_disable (WpPlugin * plugin)
{
  WpClientContextProvider *self = WP_CLIENT_CONTEXT_PROVIDER (plugin);

  g_clear_object (&self->ctx);
}

static void
wp_client_context_provider_class_init (WpClientContextProviderClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpPluginClass *plugin_class = (WpPluginClass *) klass;

  object_class->get_property = wp_client_context_provider_get_property;

  plugin_class->enable = wp_client_context_provider_enable;
  plugin_class->disable = wp_client_context_provider_disable;

  g_object_class_install_property (object_class, PROVIDER_PROP_CLIENT_CONTEXT,
      g_param_spec_object ("client-context", "client-context",
          "The client context, or NULL if not enabled", WP_TYPE_CLIENT_CONTEXT,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));
}

/*!
 * \brief Finds the client context of the core
 *
 * When it exists, the client context hosts the objects that are implemented in
 * this process: WpImplModule, WpImplNode and WpSpaDevice.
 *
 * \ingroup wpcontext
 * \since 0.6.0
 * \param core the WpCore
 * \returns (transfer full) (nullable): the client context of \a core, or NULL
 *   if the "client-context" plugin is not loaded
 */
WpClientContext *
wp_client_context_find (WpCore * core)
{
  g_autoptr (WpPlugin) c = NULL;
  WpClientContext *ctx = NULL;

  g_return_val_if_fail (WP_IS_CORE (core), NULL);

  c = wp_plugin_find (core, "client-context");
  if (WP_IS_CLIENT_CONTEXT_PROVIDER (c))
    ctx = WP_CLIENT_CONTEXT_PROVIDER (c)->ctx;
  return ctx ? g_object_ref (ctx) : NULL;
}
