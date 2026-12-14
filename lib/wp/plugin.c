/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "wp.h"
#include "private/plugin.h"
#include "private/context.h"
#include "private/registry.h"

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-plugin")

/*! \defgroup wpplugin WpPlugin */
/*!
 * \struct WpPlugin
 *
 * WpPlugin is a base class for objects that provide functionality to the
 * WirePlumber daemon.
 *
 * Typically, a plugin is created within a module and then registered to
 * make it available for use by the daemon. The daemon is responsible for
 * calling wp_object_activate() on it after all modules have been loaded,
 * the core is connected and the initial discovery of global objects is
 * done.
 *
 * Being a WpObject subclass, the plugin inherits WpObject's activation system.
 * For most implementations, there is only need for activating one
 * feature, WP_PLUGIN_FEATURE_ENABLED, and this can be done by implementing
 * only WpPluginClass::enable() and WpPluginClass::disable().
 * For more advanced plugins that need to have more features, you may
 * implement directly the functions of WpObjectClass and ignore the ones of
 * WpPluginClass.
 *
 * \gproperties
 *
 * \gproperty{name, gchar *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The name of this plugin}
 *
 * \gproperty{arguments, WpSpaJson *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The arguments of this plugin}
 */

enum {
  PROP_0,
  PROP_NAME,
  PROP_ARGUMENTS,
};

typedef struct _WpPluginPrivate WpPluginPrivate;
struct _WpPluginPrivate
{
  GQuark name_quark;
  WpSpaJson *arguments;
};

/* key: factory name, value: GType */
static GHashTable *plugin_factories = NULL;

G_DEFINE_ABSTRACT_TYPE_WITH_PRIVATE (WpPlugin, wp_plugin, WP_TYPE_OBJECT)

static void
wp_plugin_init (WpPlugin * self)
{
}

static void
wp_plugin_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpPlugin *self = WP_PLUGIN (object);
  WpPluginPrivate *priv = wp_plugin_get_instance_private (self);

  switch (property_id) {
  case PROP_NAME:
    priv->name_quark = g_quark_from_string (g_value_get_string (value));
    break;
  case PROP_ARGUMENTS:
    priv->arguments = g_value_dup_boxed (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_plugin_get_property (GObject * object, guint property_id,
    GValue * value, GParamSpec * pspec)
{
  WpPlugin *self = WP_PLUGIN (object);
  WpPluginPrivate *priv = wp_plugin_get_instance_private (self);

  switch (property_id) {
  case PROP_NAME:
    g_value_set_string (value, g_quark_to_string (priv->name_quark));
    break;
  case PROP_ARGUMENTS:
    g_value_set_boxed (value, priv->arguments);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static WpObjectFeatures
wp_plugin_get_supported_features (WpObject * self)
{
  return WP_PLUGIN_FEATURE_ENABLED;
}

enum {
  STEP_ENABLE = WP_TRANSITION_STEP_CUSTOM_START,
};

static guint
wp_plugin_activate_get_next_step (WpObject * object,
    WpFeatureActivationTransition * transition, guint step,
    WpObjectFeatures missing)
{
  /* we only support ENABLED, so this is the only
     feature that can be in @em missing */
  g_return_val_if_fail (missing == WP_PLUGIN_FEATURE_ENABLED,
      WP_TRANSITION_STEP_ERROR);

  return STEP_ENABLE;
}

static void
wp_plugin_activate_execute_step (WpObject * object,
    WpFeatureActivationTransition * transition, guint step,
    WpObjectFeatures missing)
{
  switch (step) {
  case STEP_ENABLE: {
    WpPlugin *self = WP_PLUGIN (object);
    wp_info_object (self, "enabling plugin '%s'", wp_plugin_get_name (self));
    g_return_if_fail (WP_PLUGIN_GET_CLASS (self)->enable);
    WP_PLUGIN_GET_CLASS (self)->enable (self, WP_TRANSITION (transition));
    break;
  }
  case WP_TRANSITION_STEP_ERROR:
    break;
  default:
    g_assert_not_reached ();
  }
}

static void
wp_plugin_deactivate (WpObject * object, WpObjectFeatures features)
{
  if (features & WP_PLUGIN_FEATURE_ENABLED) {
    WpPlugin *self = WP_PLUGIN (object);
    wp_info_object (self, "disabling plugin '%s'", wp_plugin_get_name (self));
    if (WP_PLUGIN_GET_CLASS (self)->disable)
      WP_PLUGIN_GET_CLASS (self)->disable (self);
    wp_object_update_features (WP_OBJECT (self), 0, WP_PLUGIN_FEATURE_ENABLED);
  }
}

static void
wp_plugin_finalize (GObject * object)
{
  WpPluginPrivate *priv = wp_plugin_get_instance_private (WP_PLUGIN (object));

  g_clear_pointer (&priv->arguments, wp_spa_json_unref);

  G_OBJECT_CLASS (wp_plugin_parent_class)->finalize (object);
}

static void
wp_plugin_class_init (WpPluginClass * klass)
{
  GObjectClass * object_class = (GObjectClass *) klass;
  WpObjectClass * wpobject_class = (WpObjectClass *) klass;

  object_class->finalize = wp_plugin_finalize;
  object_class->set_property = wp_plugin_set_property;
  object_class->get_property = wp_plugin_get_property;

  wpobject_class->get_supported_features = wp_plugin_get_supported_features;
  wpobject_class->activate_get_next_step = wp_plugin_activate_get_next_step;
  wpobject_class->activate_execute_step = wp_plugin_activate_execute_step;
  wpobject_class->deactivate = wp_plugin_deactivate;

  g_object_class_install_property (object_class, PROP_NAME,
      g_param_spec_string ("name", "name",
          "The name of this plugin", NULL,
          G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));

  g_object_class_install_property (object_class, PROP_ARGUMENTS,
      g_param_spec_boxed ("arguments", "arguments",
          "The arguments of this plugin", WP_TYPE_SPA_JSON,
          G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));
}

static gboolean
find_plugin_func (gpointer plugin, gpointer name_quark)
{
  if (!WP_IS_PLUGIN (plugin))
    return FALSE;

  WpPluginPrivate *priv = wp_plugin_get_instance_private (plugin);
  return priv->name_quark == GPOINTER_TO_UINT (name_quark);
}

/*!
 * \brief Looks up a plugin.
 *
 * \ingroup wpplugin
 * \param core the core
 * \param plugin_name the lookup name
 * \returns (transfer full) (nullable): the plugin matching the lookup name
 */
WpPlugin *
wp_plugin_find (WpCore * core, const gchar * plugin_name)
{
  g_return_val_if_fail (WP_IS_CORE (core), NULL);

  GQuark q = g_quark_try_string (plugin_name);
  if (q == 0)
    return NULL;
  GObject *p = wp_registry_find_object (wp_core_get_registry (core),
      (GEqualFunc) find_plugin_func, GUINT_TO_POINTER (q));
  return p ? WP_PLUGIN (p) : NULL;
}

/*!
 * \brief Retrieves the name of a plugin.
 *
 * \ingroup wpplugin
 * \param self the plugin
 * \returns the name of this plugin
 */
const gchar *
wp_plugin_get_name (WpPlugin * self)
{
  g_return_val_if_fail (WP_IS_PLUGIN (self), NULL);

  WpPluginPrivate *priv = wp_plugin_get_instance_private (self);
  return g_quark_to_string (priv->name_quark);
}

/*!
 * \brief Retrieves the arguments of a plugin.
 *
 * \ingroup wpplugin
 * \since 0.6.0
 * \param self the plugin
 * \returns (transfer none) (nullable): the arguments of this plugin
 */
WpSpaJson *
wp_plugin_get_arguments (WpPlugin * self)
{
  g_return_val_if_fail (WP_IS_PLUGIN (self), NULL);

  WpPluginPrivate *priv = wp_plugin_get_instance_private (self);
  return priv->arguments;
}

/* Registers a plugin factory, which wp_plugin_builtin_factory_make() uses to
   create plugins of type named factory_name; returns FALSE if a factory with
   the same name is already registered */
static gboolean
wp_plugin_builtin_factory_register (const gchar * factory_name, GType type)
{
  g_return_val_if_fail (factory_name, FALSE);
  g_return_val_if_fail (g_type_is_a (type, WP_TYPE_PLUGIN), FALSE);

  if (!plugin_factories)
    plugin_factories = g_hash_table_new_full (g_str_hash, g_str_equal,
        g_free, NULL);

  if (g_hash_table_contains (plugin_factories, factory_name)) {
    wp_warning ("plugin factory '%s' is already registered", factory_name);
    return FALSE;
  }

  g_hash_table_insert (plugin_factories, g_strdup (factory_name),
      GSIZE_TO_POINTER (type));
  return TRUE;
}

/* Creates a plugin named after its factory; (transfer full) (nullable) */
WpPlugin *
wp_plugin_builtin_factory_make (WpCore * core, const gchar * factory_name,
    WpSpaJson * args, GError ** error)
{
  GType type = G_TYPE_INVALID;

  g_return_val_if_fail (WP_IS_CORE (core), NULL);
  g_return_val_if_fail (factory_name, NULL);

  if (plugin_factories)
    type = GPOINTER_TO_SIZE (g_hash_table_lookup (plugin_factories,
        factory_name));
  if (type == G_TYPE_INVALID) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "no plugin factory named '%s'", factory_name);
    return NULL;
  }

  return g_object_new (type,
      "core", core,
      "name", factory_name,
      "arguments", args,
      NULL);
}

/**
 * \var _WpPluginClass::enable
 *
 * \brief Enables the plugin. The plugin is required to start any operations
 * only when this method is called and not before.
 *
 * When enabling the plugin is done, you must call wp_object_update_features()
 * with WP_PLUGIN_FEATURE_ENABLED marked as activated, or return an error
 * on \a transition.
 *
 * \param self the plugin
 * \param transition the activation transition
 */

/**
 * \var _WpPluginClass::disable
 *
 * \brief Disables the plugin. The plugin is required to stop all operations
 * and release all resources associated with it.
 *
 * \param self the plugin
 */

/* WpEnsureNoMediaSession */

/* Fails its activation if pipewire-media-session is running */

#define WP_TYPE_ENSURE_NO_MEDIA_SESSION (wp_ensure_no_media_session_get_type ())
G_DECLARE_FINAL_TYPE (WpEnsureNoMediaSession, wp_ensure_no_media_session,
    WP, ENSURE_NO_MEDIA_SESSION, WpPlugin)

struct _WpEnsureNoMediaSession
{
  WpPlugin parent;

  WpObjectManager *om;
};

G_DEFINE_TYPE (WpEnsureNoMediaSession, wp_ensure_no_media_session,
    WP_TYPE_PLUGIN)

static void
wp_ensure_no_media_session_init (WpEnsureNoMediaSession * self)
{
}

static void
on_om_installed (WpObjectManager * om, GAsyncResult * res, gpointer d)
{
  g_autoptr (WpTransition) transition = WP_TRANSITION (d);
  WpEnsureNoMediaSession *self = wp_transition_get_source_object (transition);
  g_autoptr (GError) error = NULL;
  guint n_objects;

  /* ignore an object manager that was dropped while installing */
  if (om != self->om)
    return;

  if (!wp_object_activate_finish (WP_OBJECT (om), res, &error)) {
    g_clear_object (&self->om);
    wp_transition_return_error (transition, g_steal_pointer (&error));
    return;
  }

  n_objects = wp_object_manager_get_n_objects (om);
  g_clear_object (&self->om);

  if (n_objects > 0) {
    wp_transition_return_error (transition, g_error_new (
        WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "pipewire-media-session appears to be running; "
        "please stop it before starting wireplumber"));
    return;
  }

  wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
}

static void
wp_ensure_no_media_session_enable (WpPlugin * plugin, WpTransition * transition)
{
  WpEnsureNoMediaSession *self = WP_ENSURE_NO_MEDIA_SESSION (plugin);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));

  wp_info_object (core, "checking if pipewire-media-session is running...");

  g_clear_object (&self->om);
  self->om = wp_object_manager_new (core);
  wp_object_manager_add_interest (self->om, WP_TYPE_CLIENT,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
      "application.name", "=s", "pipewire-media-session", NULL);
  wp_object_activate (WP_OBJECT (self->om),
      WP_OBJECT_MANAGER_FEATURE_INSTALLED, NULL,
      (GAsyncReadyCallback) on_om_installed, g_object_ref (transition));
}

static void
wp_ensure_no_media_session_class_init (WpEnsureNoMediaSessionClass * klass)
{
  WpPluginClass *plugin_class = (WpPluginClass *) klass;

  plugin_class->enable = wp_ensure_no_media_session_enable;
}

/* Registers the built-in plugin factories */
void
wp_plugin_register_builtin_factories (void)
{
  wp_plugin_builtin_factory_register ("ensure-no-media-session",
      WP_TYPE_ENSURE_NO_MEDIA_SESSION);
  wp_plugin_builtin_factory_register ("client-context",
      WP_TYPE_CLIENT_CONTEXT_PROVIDER);
  wp_plugin_builtin_factory_register ("settings-instance", WP_TYPE_SETTINGS);
  wp_plugin_builtin_factory_register ("stream-manager", WP_TYPE_STREAM_MANAGER);
  wp_plugin_builtin_factory_register ("stream-link-manager",
      WP_TYPE_STREAM_LINK_MANAGER);
  wp_plugin_builtin_factory_register ("default-streams",
      WP_TYPE_DEFAULT_STREAMS);
  wp_plugin_builtin_factory_register ("audio-mixer", WP_TYPE_AUDIO_MIXER);
}
