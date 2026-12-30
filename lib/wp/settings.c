/* WirePlumber
 *
 * Copyright © 2022 Collabora Ltd.
 *    @author Ashok Sidipotu <ashok.sidipotu@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "core.h"
#include "error.h"
#include "settings.h"
#include "metadata.h"
#include "log.h"
#include "object-manager.h"

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-settings")

/*! \defgroup wpsettings WpSettings */

/*!
 * \struct WpSettingsSpec
 *
 * WpSettingSpec holds the specification of a setting.
 */
struct _WpSettingsSpec {
  grefcount ref;
  gchar *name;
  gchar *desc;
  WpSettingsSpecType type;
  WpSpaJson *def_value;
  WpSpaJson *min_value;
  WpSpaJson *max_value;
};

G_DEFINE_BOXED_TYPE (WpSettingsSpec, wp_settings_spec, wp_settings_spec_ref,
    wp_settings_spec_unref)

/*!
 * \brief Increases the reference count of a settings spec object
 * \ingroup wpsettings
 * \param self a settings spec object
 * \returns (transfer full): \a self with an additional reference count on it
 */
WpSettingsSpec *
wp_settings_spec_ref (WpSettingsSpec * self)
{
  g_ref_count_inc (&self->ref);
  return self;
}

static void
wp_settings_spec_free (WpSettingsSpec * self)
{
  g_clear_pointer (&self->name, g_free);
  g_clear_pointer (&self->desc, g_free);
  g_clear_pointer (&self->def_value, wp_spa_json_unref);
  g_clear_pointer (&self->min_value, wp_spa_json_unref);
  g_clear_pointer (&self->max_value, wp_spa_json_unref);
  g_slice_free (WpSettingsSpec, self);
}

/*!
 * \brief Decreases the reference count on \a self and frees it when the ref
 * count reaches zero.
 * \ingroup wpsettings
 * \param self (transfer full): a settings spec object
 */
void
wp_settings_spec_unref (WpSettingsSpec * self)
{
  if (g_ref_count_dec (&self->ref))
    wp_settings_spec_free (self);
}

static WpSettingsSpec *
wp_settings_spec_new (WpSpaJson * spec_json)
{
  WpSettingsSpec *self;
  g_autofree gchar *name = NULL;
  g_autofree gchar *desc = NULL;
  g_autofree gchar *type_str = NULL;
  WpSettingsSpecType type = WP_SETTINGS_SPEC_TYPE_UNKNOWN;
  g_autoptr (WpSpaJson) def_value = NULL;
  g_autoptr (WpSpaJson) min_value = NULL;
  g_autoptr (WpSpaJson) max_value = NULL;

  g_return_val_if_fail (spec_json, NULL);

  if (!wp_spa_json_is_object (spec_json))
    return NULL;

  /* Parse mandatory fields */
  if (!wp_spa_json_object_get (spec_json,
      "description", "s", &desc,
      "type", "s", &type_str,
      "default", "J", &def_value,
      NULL))
    return NULL;

  /* Parse optional fields */
  wp_spa_json_object_get (spec_json, "name", "s", &name, NULL);

  /* Parse type and check if values are correct */
  if (g_str_equal (type_str, "bool")) {
    type = WP_SETTINGS_SPEC_TYPE_BOOL;
    if (!wp_spa_json_is_boolean (def_value))
      return NULL;
  } else if (g_str_equal (type_str, "int")) {
    type = WP_SETTINGS_SPEC_TYPE_INT;
    if (!wp_spa_json_object_get (spec_json,
        "min", "J", &min_value,
        "max", "J", &max_value,
        NULL))
      return NULL;
    if (!wp_spa_json_is_int (def_value) ||
        !min_value || !wp_spa_json_is_int (min_value) ||
        !max_value || !wp_spa_json_is_int (max_value))
      return NULL;
  } else if (g_str_equal (type_str, "float")) {
    type = WP_SETTINGS_SPEC_TYPE_FLOAT;
    if (!wp_spa_json_object_get (spec_json,
        "min", "J", &min_value,
        "max", "J", &max_value,
        NULL))
      return NULL;
    if (!wp_spa_json_is_float (def_value) ||
        !min_value || !wp_spa_json_is_float (min_value) ||
        !max_value || !wp_spa_json_is_float (max_value))
      return NULL;
  } else if (g_str_equal (type_str, "string")) {
    type = WP_SETTINGS_SPEC_TYPE_STRING;
  } else if (g_str_equal (type_str, "array")) {
    type = WP_SETTINGS_SPEC_TYPE_ARRAY;
    if (!wp_spa_json_is_array (def_value))
      return NULL;
  } else if (g_str_equal (type_str, "object")) {
    type = WP_SETTINGS_SPEC_TYPE_OBJECT;
    if (!wp_spa_json_is_object (def_value))
      return NULL;
  } else {
    return NULL;
  }

  self = g_slice_new0 (WpSettingsSpec);
  g_ref_count_init (&self->ref);
  self->name = g_steal_pointer (&name);
  self->desc = g_steal_pointer (&desc);
  self->type = type;
  self->def_value = g_steal_pointer (&def_value);
  self->min_value = g_steal_pointer (&min_value);
  self->max_value = g_steal_pointer (&max_value);
  return self;
}

/*!
 * \brief Gets the human-readable name of a settings spec
 * \ingroup wpsettings
 * \param self the settings spec object
 * \returns (nullable): the human-readable name of the settings spec,
 * or NULL if none
 */
const gchar *
wp_settings_spec_get_name (WpSettingsSpec * self)
{
  g_return_val_if_fail (self, NULL);
  return self->name;
}

/*!
 * \brief Gets the description of a settings spec
 * \ingroup wpsettings
 * \param self the settings spec object
 * \returns the description of the settings spec
 */
const gchar *
wp_settings_spec_get_description (WpSettingsSpec * self)
{
  g_return_val_if_fail (self, NULL);
  return self->desc;
}

/*!
 * \brief Gets the type of a settings spec
 * \ingroup wpsettings
 * \param self the settings spec object
 * \returns the type of the settings spec
 */
WpSettingsSpecType
wp_settings_spec_get_value_type (WpSettingsSpec * self)
{
  g_return_val_if_fail (self, WP_SETTINGS_SPEC_TYPE_UNKNOWN);
  return self->type;
}

/*!
 * \brief Gets the default value of a settings spec
 * \ingroup wpsettings
 * \param self the settings spec object
 * \returns (transfer full): the default value of the settings spec
 */
WpSpaJson *
wp_settings_spec_get_default_value (WpSettingsSpec * self)
{
  g_return_val_if_fail (self, NULL);
  g_return_val_if_fail (self->def_value, NULL);
  return wp_spa_json_ref (self->def_value);
}

/*!
 * \brief Gets the minimum value of a settings spec.
 * \ingroup wpsettings
 * \param self the settings spec object
 * \returns (transfer full)(nullable): the minimum value of the settings spec,
 * or NULL if the spec type is not WP_SETTINGS_SPEC_TYPE_INT or
 * WP_SETTINGS_SPEC_TYPE_FLOAT
 */
WpSpaJson *
wp_settings_spec_get_min_value (WpSettingsSpec * self)
{
  g_return_val_if_fail (self, NULL);
  return self->min_value ? wp_spa_json_ref (self->min_value) : NULL;
}

/*!
 * \brief Gets the maximum value of a settings spec.
 * \ingroup wpsettings
 * \param self the settings spec object
 * \returns (transfer full)(nullable): the maximum value of the settings spec,
 * or NULL if the spec type is not WP_SETTINGS_SPEC_TYPE_INT or
 * WP_SETTINGS_SPEC_TYPE_FLOAT
 */
WpSpaJson *
wp_settings_spec_get_max_value (WpSettingsSpec * self)
{
  g_return_val_if_fail (self, NULL);
  return self->max_value ? wp_spa_json_ref (self->max_value) : NULL;
}

/*!
 * \brief Checks whether a value is compatible with the spec or not
 * \ingroup wpsettings
 * \param self the settings spec object
 * \param value (transfer none): the value to check
 * \returns TRUE if the value is compatible with the spec, FALSE otherwise
 */
gboolean
wp_settings_spec_check_value (WpSettingsSpec * self, WpSpaJson *value)
{
  g_return_val_if_fail (self, FALSE);
  g_return_val_if_fail (value, FALSE);

  switch (self->type) {
    case WP_SETTINGS_SPEC_TYPE_BOOL:
      return wp_spa_json_is_boolean (value);
    case WP_SETTINGS_SPEC_TYPE_INT: {
      gint val = 0, min = 0, max = 0;
      if (!wp_spa_json_is_int (value) || !wp_spa_json_parse_int (value, &val))
        return FALSE;
      if (!wp_spa_json_parse_int (self->min_value, &min) ||
          !wp_spa_json_parse_int (self->max_value, &max))
        return FALSE;
      return val >= min && val <= max;
    }
    case WP_SETTINGS_SPEC_TYPE_FLOAT: {
      float val = 0.0, min = 0.0, max = 0.0;
      if (wp_spa_json_is_int (value) || !wp_spa_json_is_float (value) ||
          !wp_spa_json_parse_float (value, &val))
        return FALSE;
      if (!wp_spa_json_parse_float (self->min_value, &min) ||
          !wp_spa_json_parse_float (self->max_value, &max))
        return FALSE;
      return val >= min && val <= max;
    }
    case WP_SETTINGS_SPEC_TYPE_STRING:
      /* We also accept strings without quotes, which is why we dont use
       * wp_spa_json_is_string() */
      return !wp_spa_json_is_boolean (value) && !wp_spa_json_is_int (value) &&
        !wp_spa_json_is_float (value) && !wp_spa_json_is_array (value) &&
        !wp_spa_json_is_object (value);
    case WP_SETTINGS_SPEC_TYPE_ARRAY:
      return wp_spa_json_is_array (value);
    case WP_SETTINGS_SPEC_TYPE_OBJECT:
      return wp_spa_json_is_object (value);
    default:
      break;
  }

  return FALSE;
}

/*!
 * \struct WpSettingsItem
 *
 * WpSettingsItem holds the key and value of a setting
 */
struct _WpSettingsItem
{
  gchar *key;
  WpSpaJson *value;
};

G_DEFINE_BOXED_TYPE (WpSettingsItem, wp_settings_item,
    wp_settings_item_ref, wp_settings_item_unref)

static WpSettingsItem *
wp_settings_item_new (const gchar *key, const gchar *value)
{
  WpSettingsItem *self = g_rc_box_new0 (WpSettingsItem);
  self->key = g_strdup (key);
  self->value = wp_spa_json_new_from_string (value);
  return self;
}

static void
wp_settings_item_free (gpointer p)
{
  WpSettingsItem *self = p;
  g_clear_pointer (&self->key, g_free);
  g_clear_pointer (&self->value, wp_spa_json_unref);
}

/*!
 * \brief Increases the reference count of a settings item object
 * \ingroup wpsettings
 * \param self a settings item object
 * \returns (transfer full): \a self with an additional reference count on it
 */
WpSettingsItem *
wp_settings_item_ref (WpSettingsItem *self)
{
  return g_rc_box_acquire (self);
}

/*!
 * \brief Decreases the reference count on \a self and frees it when the ref
 * count reaches zero.
 * \ingroup wpsettings
 * \param self (transfer full): a settings item object
 */
void
wp_settings_item_unref (WpSettingsItem *self)
{
  g_rc_box_release_full (self, wp_settings_item_free);
}

/*!
 * \brief Gets the key from a settings item
 *
 * \ingroup wpsettings
 * \param self the item held by the GValue that was returned from the WpIterator
 *   of wp_settings_new_iterator()
 * \returns (transfer none): the settings key of the \a item
 */
const gchar *
wp_settings_item_get_key (WpSettingsItem * self)
{
  return self->key;
}

/*!
 * \brief Gets the value from a settings item
 *
 * \ingroup wpsettings
 * \param self the item held by the GValue that was returned from the WpIterator
 *   of wp_settings_new_iterator()
 * \returns (transfer full): the settings value of the \a item
 */
WpSpaJson *
wp_settings_item_get_value (WpSettingsItem * self)
{
  return wp_spa_json_ref (self->value);
}

/*!
 * \struct WpSettings
 *
 * WpSettings loads and parses the "sm-settings" (default value) metadata, which
 * contains wireplumber settings, and provides APIs to its clients (modules, lua
 * scripts etc) to access them.
 *
 * Being a WpObject subclass, the settings inherits WpObject's activation
 * system.
 */

struct _WpSettings
{
  WpPlugin parent;

  /* element-type: Callback* */
  GPtrArray *callbacks;

  gchar *metadata_name;
  gchar *metadata_schema_name;
  gchar *metadata_persistent_name;
  gboolean wait_for_metadata;

  WpObjectManager *metadata_om;
  GWeakRef metadata;
  GWeakRef metadata_schema;
  GWeakRef metadata_persistent;

  /* the parsed specs of the schema metadata */
  GHashTable *schema;
};

typedef struct
{
  GClosure *closure;
  gchar *pattern;
} Callback;

G_DEFINE_TYPE (WpSettings, wp_settings, WP_TYPE_PLUGIN)

static void
wp_settings_init (WpSettings * self)
{
  self->wait_for_metadata = TRUE;

  g_weak_ref_init (&self->metadata, NULL);
  g_weak_ref_init (&self->metadata_schema, NULL);
  g_weak_ref_init (&self->metadata_persistent, NULL);

  self->schema = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
      (GDestroyNotify) wp_settings_spec_unref);
}

static void
wp_settings_constructed (GObject * object)
{
  WpSettings *self = WP_SETTINGS (object);
  WpSpaJson *args = wp_plugin_get_arguments (WP_PLUGIN (self));

  if (args) {
    g_autofree gchar *metadata_name = NULL;
    if (wp_spa_json_object_get (args, "metadata.name", "s", &metadata_name,
            NULL))
      self->metadata_name = g_steal_pointer (&metadata_name);
    wp_spa_json_object_get (args, "wait-for-metadata", "b",
        &self->wait_for_metadata, NULL);
  }

  if (!self->metadata_name)
    self->metadata_name = g_strdup ("sm-settings");
  self->metadata_schema_name = g_strdup_printf (
      WP_SETTINGS_SCHEMA_METADATA_NAME_PREFIX "%s", self->metadata_name);
  self->metadata_persistent_name = g_strdup_printf (
      WP_SETTINGS_PERSISTENT_METADATA_NAME_PREFIX "%s", self->metadata_name);

  G_OBJECT_CLASS (wp_settings_parent_class)->constructed (object);
}

static void
settings_notify_changed (WpSettings *self, const gchar *key, const gchar *value)
{
  for (guint i = 0; i < self->callbacks->len; i++) {
    Callback *cb = g_ptr_array_index (self->callbacks, i);

    if (g_pattern_match_simple (cb->pattern, key)) {
      g_autoptr (WpSpaJson) json = NULL;
      GValue values[3] = { G_VALUE_INIT, G_VALUE_INIT, G_VALUE_INIT };

      g_value_init (&values[0], G_TYPE_OBJECT);
      g_value_init (&values[1], G_TYPE_STRING);
      g_value_init (&values[2], WP_TYPE_SPA_JSON);

      g_value_set_object (&values[0], self);
      g_value_set_string (&values[1], key);
      json = value ? wp_spa_json_new_wrap_string (value) : NULL;
      g_value_set_boxed (&values[2], json);

      g_closure_invoke (cb->closure, NULL, 3, values, NULL);

      g_value_unset (&values[0]);
      g_value_unset (&values[1]);
      g_value_unset (&values[2]);
    }
  }
}

/* the settings are back to their default values once they are removed */
static void
settings_notify_default_cb (gpointer key, gpointer value, gpointer data)
{
  WpSettings *self = WP_SETTINGS (data);
  g_autoptr (WpSpaJson) def = wp_settings_spec_get_default_value (value);
  g_autofree gchar *def_str = def ? wp_spa_json_to_string (def) : NULL;

  settings_notify_changed (self, key, def_str);
}

static void
on_metadata_changed (WpMetadata *m, guint32 subject,
   const gchar *key, const gchar *type, const gchar *value, gpointer d)
{
  WpSettings *self = WP_SETTINGS (d);

  if (key) {
    if (value)
      wp_info_object (self, "setting \"%s\" changed to \"%s\"", key, value);
    else
      wp_info_object (self, "setting \"%s\" removed", key);

    settings_notify_changed (self, key, value);
  } else {
    wp_info_object (self, "all settings removed");
    g_hash_table_foreach (self->schema, settings_notify_default_cb, self);
  }
}

static void
on_metadata_persistent_changed (WpMetadata *m, guint32 subject,
   const gchar *key, const gchar *type, const gchar *value, gpointer d)
{
  WpSettings *self = WP_SETTINGS (d);

  if (key && value)
    wp_info_object (self, "saved setting \"%s\" changed to \"%s\"", key,
        value);
  else if (key)
    wp_info_object (self, "saved setting \"%s\" removed", key);
  else
    wp_info_object (self, "all saved settings removed");
}

static void
load_metadata (WpSettings * self, WpMetadata * m)
{
  g_autoptr (WpProperties) props = NULL;
  const gchar *metadata_name = NULL;

  /* make sure the metadata has a name */
  props = wp_global_proxy_get_global_properties (WP_GLOBAL_PROXY (m));
  if (props)
    metadata_name = wp_properties_get (props, "metadata.name");
  if (!metadata_name)
    return;

  /* sm-settings */
  if (g_str_equal (metadata_name, self->metadata_name)) {
    g_signal_connect_object (m, "changed", G_CALLBACK (on_metadata_changed),
        self, 0);
    g_weak_ref_set (&self->metadata, m);
  }

  /* schema-sm-settings */
  else if (g_str_equal (metadata_name, self->metadata_schema_name)) {
    g_autoptr (WpIterator) it = NULL;
    g_auto (GValue) item = G_VALUE_INIT;
    it = wp_metadata_new_iterator (m, 0);
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      WpMetadataItem *mi = g_value_get_boxed (&item);
      const gchar *key = wp_metadata_item_get_key (mi);
      const gchar *value = wp_metadata_item_get_value (mi);
      g_autoptr (WpSpaJson) spec_json = NULL;
      g_autoptr (WpSettingsSpec) spec = NULL;
      spec_json = wp_spa_json_new_from_string (value);
      spec = wp_settings_spec_new (spec_json);
      if (spec)
        g_hash_table_insert (self->schema, g_strdup (key),
            g_steal_pointer (&spec));
      else
        wp_warning_object (self, "malformed setting spec: %s", value);
    }
    g_weak_ref_set (&self->metadata_schema, m);
  }

  /* persistent-sm-settings */
  else if (g_str_equal (metadata_name, self->metadata_persistent_name)) {
    g_signal_connect_object (m, "changed",
        G_CALLBACK (on_metadata_persistent_changed), self, 0);
    g_weak_ref_set (&self->metadata_persistent, m);
  }
}

static void
callback_unref (Callback * self)
{
  g_free (self->pattern);
  g_clear_pointer (&self->closure, g_closure_unref);
  g_slice_free (Callback, self);
}

static WpMetadata *
lookup_metadata (WpObjectManager * om, const gchar * name)
{
  return wp_object_manager_lookup (om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s", name, NULL);
}

static void
check_metadata (WpObjectManager * om, WpTransition * transition)
{
  WpSettings *self = wp_transition_get_source_object (transition);
  g_autoptr (WpMetadata) metadata = NULL;
  g_autoptr (WpMetadata) metadata_schema = NULL;
  g_autoptr (WpMetadata) metadata_persistent = NULL;

  /* the activation may have finished meanwhile, or be about to finish */
  if (wp_transition_get_completed (transition) ||
      wp_object_test_active_features (WP_OBJECT (self),
          WP_PLUGIN_FEATURE_ENABLED))
    return;

  metadata = lookup_metadata (om, self->metadata_name);
  metadata_schema = lookup_metadata (om, self->metadata_schema_name);
  metadata_persistent = lookup_metadata (om, self->metadata_persistent_name);
  if (!metadata || !metadata_schema || !metadata_persistent) {
    if (!self->wait_for_metadata)
      wp_transition_return_error (transition, g_error_new (WP_DOMAIN_LIBRARY,
          WP_LIBRARY_ERROR_SERVICE_UNAVAILABLE,
          "could not find the %s metadata objects", self->metadata_name));
    return;
  }

  load_metadata (self, metadata);
  load_metadata (self, metadata_schema);
  load_metadata (self, metadata_persistent);
  wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
}

static void
on_metadata_om_installed (WpObjectManager * om, GAsyncResult * res, gpointer d)
{
  g_autoptr (WpTransition) transition = d;
  g_autoptr (GError) error = NULL;

  /* the activation may have been aborted meanwhile */
  if (wp_transition_get_completed (transition))
    return;

  if (!wp_object_activate_finish (WP_OBJECT (om), res, &error)) {
    wp_transition_return_error (transition, g_steal_pointer (&error));
    return;
  }

  /* all the existing metadata objects have been added at this point */
  check_metadata (om, transition);
}

static void
wp_settings_enable (WpPlugin * plugin, WpTransition * transition)
{
  WpSettings * self = WP_SETTINGS (plugin);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));

  self->callbacks = g_ptr_array_new_with_free_func
      ((GDestroyNotify) callback_unref);

  self->metadata_om = wp_object_manager_new (core);
  wp_object_manager_add_interest (self->metadata_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s",
          self->metadata_name, NULL);
  wp_object_manager_add_interest (self->metadata_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s",
          self->metadata_schema_name, NULL);
  wp_object_manager_add_interest (self->metadata_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s",
          self->metadata_persistent_name, NULL);
  wp_object_manager_request_object_features (self->metadata_om,
      WP_TYPE_METADATA, WP_OBJECT_FEATURES_ALL);
  if (self->wait_for_metadata)
    g_signal_connect_object (self->metadata_om, "objects-changed",
        G_CALLBACK (check_metadata), transition, 0);
  wp_object_activate (WP_OBJECT (self->metadata_om),
      WP_OBJECT_MANAGER_FEATURE_INSTALLED, NULL,
      (GAsyncReadyCallback) on_metadata_om_installed,
      g_object_ref (transition));

  wp_info_object (self, "looking for metadata object named %s",
      self->metadata_name);
}

static void
wp_settings_disable (WpPlugin * plugin)
{
  WpSettings *self = WP_SETTINGS (plugin);

  g_clear_object (&self->metadata_om);
  g_clear_pointer (&self->callbacks, g_ptr_array_unref);
}

/* disable() only runs while enabled, so also clean up after a failed
   activation */
static void
wp_settings_dispose (GObject * object)
{
  wp_settings_disable (WP_PLUGIN (object));

  G_OBJECT_CLASS (wp_settings_parent_class)->dispose (object);
}

static void
wp_settings_finalize (GObject * object)
{
  WpSettings *self = WP_SETTINGS (object);

  g_clear_pointer (&self->metadata_name, g_free);
  g_clear_pointer (&self->metadata_schema_name, g_free);
  g_clear_pointer (&self->metadata_persistent_name, g_free);

  g_clear_pointer (&self->schema, g_hash_table_unref);

  g_weak_ref_clear (&self->metadata);
  g_weak_ref_clear (&self->metadata_schema);
  g_weak_ref_clear (&self->metadata_persistent);

  G_OBJECT_CLASS (wp_settings_parent_class)->finalize (object);
}

static void
wp_settings_class_init (WpSettingsClass * klass)
{
  GObjectClass * object_class = (GObjectClass *) klass;
  WpPluginClass * plugin_class = (WpPluginClass *) klass;

  object_class->constructed = wp_settings_constructed;
  object_class->dispose = wp_settings_dispose;
  object_class->finalize = wp_settings_finalize;

  plugin_class->enable = wp_settings_enable;
  plugin_class->disable = wp_settings_disable;
}

/*!
 * \brief Gets the name of the metadata object that holds the settings
 *
 * \ingroup wpsettings
 * \since 0.6.0
 * \param self the settings object
 * \returns the metadata name, "sm-settings" unless set in the arguments
 */
const gchar *
wp_settings_get_metadata_name (WpSettings * self)
{
  g_return_val_if_fail (WP_IS_SETTINGS (self), NULL);

  return self->metadata_name;
}

/*!
 * \brief Subscribes callback for a given setting pattern(a glob-style pattern
 * matched using g_pattern_match_simple), this allows clients to look
 * for any changes made in settings through metadata.
 *
 * \ingroup wpsettings
 * \param self the settings object
 * \param pattern name of the pattern to match the settings with
 * \param callback (scope async): the callback triggered when the settings
 *  change.
 * \param user_data data to pass to \a callback
 * \returns the subscription ID (always greater than 0 for successful
 *  subscriptions)
 */
guintptr
wp_settings_subscribe (WpSettings *self,
    const gchar *pattern, WpSettingsChangedCallback callback,
    gpointer user_data)
{
  return wp_settings_subscribe_closure (self, pattern,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Subscribes callback for a given setting pattern(a glob-style pattern
 * matched using g_pattern_match_simple), this allows clients to look
 * for any changes made in settings through metadata.
 *
 * \ingroup wpsettings
 * \param self the settings object
 * \param pattern name of the pattern to match the settings with
 * \param closure (nullable): a GAsyncReadyCallback wrapped in a GClosure
 * \returns the subscription ID (always greater than 0 for success)
 */
guintptr
wp_settings_subscribe_closure (WpSettings *self, const gchar *pattern,
    GClosure *closure)
{
  g_return_val_if_fail (WP_IS_SETTINGS (self), 0);
  g_return_val_if_fail (pattern, 0);
  g_return_val_if_fail (closure, 0);

  Callback *cb = g_slice_new0 (Callback);
  g_return_val_if_fail (cb, 0);

  cb->closure = g_closure_ref (closure);
  g_closure_sink (closure);
  if (G_CLOSURE_NEEDS_MARSHAL (closure))
    g_closure_set_marshal (closure, g_cclosure_marshal_generic);

  cb->pattern = g_strdup (pattern);

  g_ptr_array_add (self->callbacks, cb);

  wp_debug_object (self, "callback(%p) subscribed for pattern(%s)",
      (void *) cb, pattern);

  return (guintptr) cb;
}

/*!
 * \brief Unsubscribes callback for a given subscription_id.
 *
 * \ingroup wpsettings
 * \param self the settings object
 * \param subscription_id identifies the callback
 * \returns TRUE if success, FALSE otherwise
 */
gboolean
wp_settings_unsubscribe (WpSettings *self, guintptr subscription_id)
{
  gboolean ret = FALSE;
  g_return_val_if_fail (WP_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (subscription_id, FALSE);

  Callback *cb = (Callback *) subscription_id;

  ret = g_ptr_array_remove (self->callbacks, cb);

  wp_debug_object (self, "callback(%p) unsubscription %s", (void *) cb,
      (ret)? "succeeded": "failed");

  return ret;
}

/*!
 * \brief Gets the WpSpaJson value of a setting
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting
 * \returns (transfer full) (nullable): The WpSpaJson value of the setting, or
 * NULL if the setting does not exist
 */
WpSpaJson *
wp_settings_get (WpSettings *self, const gchar *name)
{
  g_autoptr (WpMetadata) m = NULL;
  const gchar *value;
  g_autoptr (WpSettingsSpec) spec = NULL;

  g_return_val_if_fail (WP_IS_SETTINGS (self), NULL);
  g_return_val_if_fail (name, NULL);

  spec = wp_settings_get_spec (self, name);
  if (!spec) {
    wp_warning ("Setting '%s' does not exist in the settings schema", name);
    return NULL;
  }

  m = g_weak_ref_get (&self->metadata);
  value = m ? wp_metadata_find (m, 0, name, NULL) : NULL;
  return value ? wp_spa_json_new_from_string (value) :
      wp_settings_spec_get_default_value (spec);
}

/*!
 * \brief Gets the WpSpaJson saved value of a setting
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting
 * \returns (transfer full) (nullable): The WpSpaJson saved value of the
 * setting, or NULL if the setting does not exist
 */
WpSpaJson *
wp_settings_get_saved (WpSettings *self, const gchar *name)
{
  g_autoptr (WpMetadata) m = NULL;
  const gchar *value;
  g_autoptr (WpSettingsSpec) spec = NULL;

  g_return_val_if_fail (WP_IS_SETTINGS (self), NULL);
  g_return_val_if_fail (name, NULL);

  spec = wp_settings_get_spec (self, name);
  if (!spec) {
    wp_warning ("Setting '%s' does not exist in the settings schema", name);
    return NULL;
  }

  m = g_weak_ref_get (&self->metadata_persistent);
  value = m ? wp_metadata_find (m, 0, name, NULL) : NULL;
  return value ? wp_spa_json_new_from_string (value) : NULL;
}

/*!
 * \brief Gets the specification of a setting
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting
 * \returns (transfer full) (nullable): the specification of the setting
 */
WpSettingsSpec *
wp_settings_get_spec (WpSettings *self, const gchar *name)
{
  WpSettingsSpec *spec;

  g_return_val_if_fail (WP_IS_SETTINGS (self), NULL);
  g_return_val_if_fail (name, NULL);

  spec = g_hash_table_lookup (self->schema, name);
  return spec ? wp_settings_spec_ref (spec) : NULL;
}

/* a change of a setting waiting for the metadata to store it */
typedef struct _SettingsChange SettingsChange;
struct _SettingsChange
{
  GTask *task;
  GClosure *closure;
};

static SettingsChange *
settings_change_new (WpSettings * self, GCancellable * cancellable,
    GClosure * closure)
{
  SettingsChange *c = g_slice_new0 (SettingsChange);

  g_closure_sink (g_closure_ref (closure));
  if (G_CLOSURE_NEEDS_MARSHAL (closure))
    g_closure_set_marshal (closure, g_cclosure_marshal_VOID__OBJECT);
  c->task = g_task_new (self, cancellable, NULL, NULL);
  c->closure = closure;
  return c;
}

static void
settings_change_free (SettingsChange * c)
{
  g_clear_pointer (&c->closure, g_closure_unref);
  g_clear_object (&c->task);
  g_slice_free (SettingsChange, c);
}

static void
complete_settings_change (SettingsChange * c, GError * error)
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

  settings_change_free (c);
}

static void
on_settings_change_done (WpMetadata * m, GAsyncResult * res,
    SettingsChange * c)
{
  GError *error = NULL;

  wp_metadata_change_finish (m, res, &error);
  complete_settings_change (c, error);
}

static void
settings_change (WpSettings * self, WpMetadata * m, const gchar * name,
    const gchar * type, const gchar * value, GCancellable * cancellable,
    GClosure * closure)
{
  wp_metadata_set (m, 0, name, type, value, cancellable,
      (GAsyncReadyCallback) on_settings_change_done,
      settings_change_new (self, cancellable, closure));
}

/*!
 * \brief Sets a new setting value
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting
 * \param value (transfer none): the JSON value of the setting
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the setting is stored
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_set (WpSettings *self, const gchar *name, WpSpaJson *value,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_set_closure (self, name, value, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Sets a new setting value, invoking \a closure once it is stored
 *
 * The setting is stored once the change comes back from PipeWire; see
 * wp_metadata_set_closure().
 *
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting
 * \param value (transfer none): the JSON value of the setting
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   setting is stored; call wp_settings_change_finish() from it
 */
void
wp_settings_set_closure (WpSettings *self, const gchar *name,
    WpSpaJson *value, GCancellable * cancellable, GClosure * closure)
{
  g_autoptr (WpMetadata) m = NULL;
  g_autoptr (WpSettingsSpec) spec = NULL;
  g_autofree gchar *value_str = NULL;

  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);
  g_return_if_fail (name);
  g_return_if_fail (value);

  m = g_weak_ref_get (&self->metadata);
  if (!m) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "The settings metadata is not available"));
    return;
  }

  spec = wp_settings_get_spec (self, name);
  if (!spec) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "Setting '%s' does not exist in the settings schema", name));
    return;
  }

  value_str = wp_spa_json_to_string (value);
  if (!wp_settings_spec_check_value (spec, value)) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "Cannot set setting '%s' with value: %s", name, value_str));
    return;
  }

  settings_change (self, m, name, "Spa:String:JSON", value_str, cancellable,
      closure);
}

/*!
 * \brief Resets the setting to its default value
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting to reset
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the setting is stored
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_reset (WpSettings *self, const char *name,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_reset_closure (self, name, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Resets the setting to its default value, invoking \a closure once
 * it is stored
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting to reset
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   setting is stored; call wp_settings_change_finish() from it
 */
void
wp_settings_reset_closure (WpSettings *self, const char *name,
    GCancellable * cancellable, GClosure * closure)
{
  g_autoptr (WpSettingsSpec) spec = NULL;
  g_autoptr (WpSpaJson) def_value = NULL;

  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);
  g_return_if_fail (name);

  spec = wp_settings_get_spec (self, name);
  if (!spec) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "Setting '%s' does not exist in the settings schema", name));
    return;
  }

  def_value = wp_settings_spec_get_default_value (spec);
  wp_settings_set_closure (self, name, def_value, cancellable, closure);
}

/*!
 * \brief Saves a setting to make it persistent after reboot
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting to be saved
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the saved setting is stored
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_save (WpSettings *self, const char *name,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_save_closure (self, name, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Saves a setting to make it persistent after reboot, invoking
 * \a closure once it is stored
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the setting to be saved
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   saved setting is stored; call wp_settings_change_finish() from it
 */
void
wp_settings_save_closure (WpSettings *self, const char *name,
    GCancellable * cancellable, GClosure * closure)
{
  g_autoptr (WpMetadata) mp = NULL;
  g_autoptr (WpSpaJson) value = NULL;
  g_autofree gchar *value_str = NULL;

  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);
  g_return_if_fail (name);

  mp = g_weak_ref_get (&self->metadata_persistent);
  if (!mp) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "The persistent settings metadata is not available"));
    return;
  }

  value = wp_settings_get (self, name);
  if (!value) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "Setting '%s' does not exist in the settings schema", name));
    return;
  }

  value_str = wp_spa_json_to_string (value);
  settings_change (self, mp, name, "Spa:String:JSON", value_str, cancellable,
      closure);
}

/*!
 * \brief Deletes a saved setting, going back to its configuration value
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the saved setting to be deleted
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the saved setting is removed
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_delete (WpSettings *self, const char *name,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_delete_closure (self, name, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Deletes a saved setting, going back to its configuration value and
 * invoking \a closure once it is removed
 * \ingroup wpsettings
 * \param self the settings object
 * \param name the name of the saved setting to be deleted
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   saved setting is removed; call wp_settings_change_finish() from it
 */
void
wp_settings_delete_closure (WpSettings *self, const char *name,
    GCancellable * cancellable, GClosure * closure)
{
  g_autoptr (WpMetadata) mp = NULL;
  g_autoptr (WpSettingsSpec) spec = NULL;

  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);
  g_return_if_fail (name);

  spec = wp_settings_get_spec (self, name);
  if (!spec) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "Setting '%s' does not exist in the settings schema", name));
    return;
  }

  mp = g_weak_ref_get (&self->metadata_persistent);
  if (!mp) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "The persistent settings metadata is not available"));
    return;
  }

  settings_change (self, mp, name, NULL, NULL, cancellable, closure);
}

typedef void (*SettingsChangeFunc) (WpSettings *self, const char *name,
    GCancellable * cancellable, GClosure * closure);

/* the settings changed one after the other by the _all() functions */
typedef struct _SettingsChangeAll SettingsChangeAll;
struct _SettingsChangeAll
{
  SettingsChange *c;
  SettingsChangeFunc func;
  GPtrArray *names;
  guint next;
};

static void settings_change_next (SettingsChangeAll * all);

static void
complete_settings_change_all (SettingsChangeAll * all, GError * error)
{
  complete_settings_change (all->c, error);
  g_ptr_array_unref (all->names);
  g_slice_free (SettingsChangeAll, all);
}

static void
on_settings_change_all_done (WpSettings * self, GAsyncResult * res,
    SettingsChangeAll * all)
{
  GError *error = NULL;

  if (!wp_settings_change_finish (self, res, &error))
    complete_settings_change_all (all, error);
  else
    settings_change_next (all);
}

/* changes the next setting, or completes once all of them are changed */
static void
settings_change_next (SettingsChangeAll * all)
{
  GTask *task = all->c->task;

  if (all->next == all->names->len) {
    complete_settings_change_all (all, NULL);
    return;
  }
  all->func (g_task_get_source_object (task),
      g_ptr_array_index (all->names, all->next++),
      g_task_get_cancellable (task),
      g_cclosure_new (G_CALLBACK (on_settings_change_all_done), all, NULL));
}

static void
settings_change_all (WpSettings * self, SettingsChangeFunc func,
    GCancellable * cancellable, GClosure * closure)
{
  g_autoptr (WpMetadata) m = g_weak_ref_get (&self->metadata);
  SettingsChangeAll *all = g_slice_new0 (SettingsChangeAll);

  all->c = settings_change_new (self, cancellable, closure);
  all->func = func;
  all->names = g_ptr_array_new_with_free_func (g_free);

  /* copied, as the changes may change the metadata */
  if (m) {
    g_autoptr (WpIterator) it = wp_metadata_new_iterator (m, 0);
    g_auto (GValue) item = G_VALUE_INIT;
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      WpMetadataItem *mi = g_value_get_boxed (&item);
      g_ptr_array_add (all->names, g_strdup (wp_metadata_item_get_key (mi)));
    }
  }

  settings_change_next (all);
}

/*!
 * \brief Resets all the settings to their default value
 * \ingroup wpsettings
 * \param self the settings object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the settings are stored
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_reset_all (WpSettings *self, GCancellable * cancellable,
    GAsyncReadyCallback callback, gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_reset_all_closure (self, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Resets all the settings to their default value, invoking \a closure
 * once they are stored
 * \ingroup wpsettings
 * \param self the settings object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   settings are stored; call wp_settings_change_finish() from it
 */
void
wp_settings_reset_all_closure (WpSettings *self, GCancellable * cancellable,
    GClosure * closure)
{
  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);

  settings_change_all (self, wp_settings_reset_closure, cancellable, closure);
}

/*!
 * \brief Saves all the settings to make them persistent after reboot
 * \ingroup wpsettings
 * \param self the settings object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the saved settings are stored
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_save_all (WpSettings *self, GCancellable * cancellable,
    GAsyncReadyCallback callback, gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_save_all_closure (self, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Saves all the settings to make them persistent after reboot,
 * invoking \a closure once they are stored
 * \ingroup wpsettings
 * \param self the settings object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   saved settings are stored; call wp_settings_change_finish() from it
 */
void
wp_settings_save_all_closure (WpSettings *self, GCancellable * cancellable,
    GClosure * closure)
{
  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);

  settings_change_all (self, wp_settings_save_closure, cancellable, closure);
}

/*!
 * \brief Deletes all saved settings, going back to their configuration values
 * \ingroup wpsettings
 * \param self the settings object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param callback (scope async)(closure user_data): a function to call
 *   when the saved settings are removed
 * \param user_data (closure): data for \a callback
 */
void
wp_settings_delete_all (WpSettings *self, GCancellable * cancellable,
    GAsyncReadyCallback callback, gpointer user_data)
{
  g_return_if_fail (callback);

  wp_settings_delete_all_closure (self, cancellable,
      g_cclosure_new (G_CALLBACK (callback), user_data, NULL));
}

/*!
 * \brief Deletes all saved settings, going back to their configuration values
 * and invoking \a closure once they are removed
 * \ingroup wpsettings
 * \param self the settings object
 * \param cancellable (nullable): a cancellable for the async operation
 * \param closure (transfer floating): a closure to invoke when the
 *   saved settings are removed; call wp_settings_change_finish() from it
 */
void
wp_settings_delete_all_closure (WpSettings *self, GCancellable * cancellable,
    GClosure * closure)
{
  g_autoptr (WpMetadata) mp = NULL;

  g_return_if_fail (WP_IS_SETTINGS (self));
  g_return_if_fail (closure);

  mp = g_weak_ref_get (&self->metadata_persistent);
  if (!mp) {
    complete_settings_change (settings_change_new (self, cancellable, closure),
        g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
            "The persistent settings metadata is not available"));
    return;
  }

  wp_metadata_clear (mp, cancellable,
      (GAsyncReadyCallback) on_settings_change_done,
      settings_change_new (self, cancellable, closure));
}

/*!
 * \brief Finishes a change started by wp_settings_set(), wp_settings_reset(),
 * wp_settings_save(), wp_settings_delete() or their _all() variants
 * \ingroup wpsettings
 * \param self the settings object
 * \param res the async result
 * \param error (out)(optional): the reported error of the operation, if any
 * \returns TRUE if the change is stored, FALSE if there was an error
 */
gboolean
wp_settings_change_finish (WpSettings *self, GAsyncResult * res,
    GError ** error)
{
  g_return_val_if_fail (WP_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (res, self), FALSE);

  return g_task_propagate_boolean (G_TASK (res), error);
}

/*!
 * \brief Iterates over settings
 * \ingroup wpsettings
 * \param self the settings object
 * \returns (transfer full): an iterator that iterates over the settings.
 */
WpIterator *
wp_settings_new_iterator (WpSettings *self)
{
  g_autoptr (WpMetadata) m = NULL;
  g_autoptr (WpIterator) it = NULL;
  g_auto (GValue) item = G_VALUE_INIT;
  GPtrArray *items;

  g_return_val_if_fail (WP_IS_SETTINGS (self), NULL);

  m = g_weak_ref_get (&self->metadata);
  if (!m)
    return NULL;

  items = g_ptr_array_new_with_free_func (
      (GDestroyNotify) wp_settings_item_unref);
  it = wp_metadata_new_iterator (m, 0);
  for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
    WpMetadataItem *mi = g_value_get_boxed (&item);
    g_ptr_array_add (items, wp_settings_item_new (
        wp_metadata_item_get_key (mi), wp_metadata_item_get_value (mi)));
  }
  return wp_iterator_new_ptr_array (items, WP_TYPE_SETTINGS_ITEM);
}
