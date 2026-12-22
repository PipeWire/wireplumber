/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <libintl.h>
#include <glib/gstdio.h>
#include <wp/wp.h>
#include <pipewire/pipewire.h>
#include <wplua/wplua.h>
#include "../script.h"

#define WP_LOCAL_LOG_TOPIC log_topic_lua_scripting
WP_LOG_TOPIC_EXTERN (log_topic_lua_scripting)

#define URI_API "resource:///org/freedesktop/pipewire/wireplumber/m-lua-scripting/api.lua"

void wp_lua_scripting_pod_init (lua_State *L);
void wp_lua_scripting_json_init (lua_State *L);
void push_luajson (lua_State *L, WpSpaJson *json, gint n_recursions);

/* helpers */

static WpCore *
get_wp_core (lua_State *L)
{
  WpCore *core = NULL;
  lua_pushliteral (L, "wireplumber_core");
  lua_gettable (L, LUA_REGISTRYINDEX);
  core = lua_touserdata (L, -1);
  lua_pop (L, 1);
  return core;
}

/* GLib */

static int
glib_get_monotonic_time (lua_State *L)
{
  lua_pushinteger (L, g_get_monotonic_time ());
  return 1;
}

static int
glib_get_real_time (lua_State *L)
{
  lua_pushinteger (L, g_get_real_time ());
  return 1;
}

static gboolean
access_parse_mode (const gchar * mode_str, gint *mode)
{
  *mode = 0;

  if (!mode_str)
    return FALSE;
  else {
    for (guint i = 0; i < strlen (mode_str); i++) {
      switch (mode_str[i]) {
        case 'r': *mode |= R_OK; break;
        case 'w': *mode |= W_OK; break;
        case 'x': *mode |= X_OK; break;
        case 'f': *mode |= F_OK; break;
        case '-': break;
        default:
          return FALSE;
      }
    }
  }
  return TRUE;
}

static int
glib_access (lua_State *L)
{
  const gchar *filename = luaL_checkstring (L, 1);
  int mode = 0;
  if (!access_parse_mode (luaL_checkstring (L, 2), &mode))
      luaL_error (L, "invalid mode string: '%s'", lua_tostring (L, 2));
  lua_pushboolean (L, g_access (filename, mode) >= 0);
  return 1;
}

static const luaL_Reg glib_methods[] = {
  { "get_monotonic_time", glib_get_monotonic_time },
  { "get_real_time", glib_get_real_time },
  { "access", glib_access },
  { NULL, NULL }
};

/* GSource */

static int
source_destroy (lua_State *L)
{
  GSource *source = wplua_checkboxed (L, 1, G_TYPE_SOURCE);
  g_source_destroy (source);
  return 0;
}

static const luaL_Reg source_methods[] = {
  { "destroy", source_destroy },
  { NULL, NULL }
};

/* i18n */

static int
i18n_gettext (lua_State *L)
{
  const gchar * msgid = luaL_checkstring (L, 1);
  lua_pushstring (L, dgettext (GETTEXT_PACKAGE, msgid));
  return 1;
}

static int
i18n_ngettext (lua_State *L)
{
  const gchar * msgid = luaL_checkstring (L, 1);
  const gchar *msgid_plural = luaL_checkstring (L, 2);
  gulong n = luaL_checkinteger (L, 3);
  lua_pushstring (L, dngettext (GETTEXT_PACKAGE, msgid, msgid_plural, n));
  return 1;
}

static const luaL_Reg i18n_funcs[] = {
  { "gettext", i18n_gettext },
  { "ngettext", i18n_ngettext },
  { NULL, NULL }
};

/* WpCore */

static int
core_get_properties (lua_State *L)
{
  WpCore * core = get_wp_core (L);
  WpProperties *p = wp_connection_get_properties (
      wp_core_get_connection (core));
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, p);
  return 1;
}

static int
core_get_info (lua_State *L)
{
  WpConnection * connection = wp_core_get_connection (get_wp_core (L));
  WpProperties *p = wp_connection_get_remote_properties (connection);

  lua_newtable (L);
  lua_pushinteger (L, wp_connection_get_remote_cookie (connection));
  lua_setfield (L, -2, "cookie");
  lua_pushstring (L, wp_connection_get_remote_name (connection));
  lua_setfield (L, -2, "name");
  lua_pushstring (L, wp_connection_get_remote_user_name (connection));
  lua_setfield (L, -2, "user_name");
  lua_pushstring (L, wp_connection_get_remote_host_name (connection));
  lua_setfield (L, -2, "host_name");
  lua_pushstring (L, wp_connection_get_remote_version (connection));
  lua_setfield (L, -2, "version");
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, p);
  lua_setfield (L, -2, "properties");
  return 1;
}

static int
core_get_vm_type (lua_State *L)
{
  WpCore * core = get_wp_core (L);
  WpMainContext *wp_ctx =
      wp_core_get_main_context (core);
  g_autofree gchar *vm = wp_context_get_vm_type (WP_CONTEXT (wp_ctx));
  lua_pushstring (L, vm);
  return 1;
}

static int
core_get_own_bound_id (lua_State *L)
{
  WpCore * core = get_wp_core (L);
  guint32 id = wp_connection_get_own_bound_id (wp_core_get_connection (core));
  lua_pushinteger (L, id);
  return 1;
}

static int
idle_add_on_context (lua_State *L, WpContext *context, int idx)
{
  GSource *source = NULL;
  luaL_checktype (L, idx, LUA_TFUNCTION);
  wp_context_idle_add_closure (context, &source,
      wplua_function_to_closure (L, idx));
  wplua_pushboxed (L, G_TYPE_SOURCE, source);
  return 1;
}

static int
core_idle_add (lua_State *L)
{
  return idle_add_on_context (L,
      WP_CONTEXT (wp_core_get_main_context (get_wp_core (L))), 1);
}

static int
timeout_add_on_context (lua_State *L, WpContext *context, int idx)
{
  GSource *source = NULL;
  lua_Integer timeout_ms = luaL_checkinteger (L, idx);
  luaL_checktype (L, idx + 1, LUA_TFUNCTION);
  wp_context_timeout_add_closure (context, &source, timeout_ms,
      wplua_function_to_closure (L, idx + 1));
  wplua_pushboxed (L, G_TYPE_SOURCE, source);
  return 1;
}

static int
core_timeout_add (lua_State *L)
{
  return timeout_add_on_context (L,
      WP_CONTEXT (wp_core_get_main_context (get_wp_core (L))), 1);
}

static void
on_core_done (WpConnection * connection, GAsyncResult * res, GClosure * closure)
{
  g_autoptr (GError) error = NULL;
  GValue val = G_VALUE_INIT;
  int n_vals = 0;

  if (wp_connection_sync_finish (connection, res, &error) < 0) {
    g_value_init (&val, G_TYPE_ERROR);
    g_value_set_boxed (&val, error);
    n_vals = 1;
  }
  g_closure_invoke (closure, NULL, n_vals, &val, NULL);
  g_value_unset (&val);
  g_closure_invalidate (closure);
  g_closure_unref (closure);
}

static int
sync_connection (lua_State *L, WpConnection *connection, int idx)
{
  luaL_checktype (L, idx, LUA_TFUNCTION);
  GClosure * closure = wplua_function_to_closure (L, idx);
  g_closure_sink (g_closure_ref (closure));
  lua_pushinteger (L, wp_connection_sync (connection, NULL,
      (GAsyncReadyCallback) on_core_done, closure));
  return 1;
}

static int
core_sync (lua_State *L)
{
  return sync_connection (L, wp_core_get_connection (get_wp_core (L)), 1);
}

static gboolean
core_disconnect (WpCore * core)
{
  wp_object_deactivate (WP_OBJECT (core), WP_CORE_FEATURE_CONNECTED);
  return G_SOURCE_REMOVE;
}

static int
core_quit (lua_State *L)
{
  WpCore * core = get_wp_core (L);
  g_autoptr (WpProperties) p =
      wp_connection_get_properties (wp_core_get_connection (core));
  const gchar *daemon = wp_properties_get (p, "wireplumber.daemon");
  if (!g_strcmp0 (daemon, "true")) {
    wp_warning ("script attempted to quit, but the engine is "
        "running in the wireplumber daemon; ignoring");
    return 0;
  }

  /* disconnecting the core will immediately destroy the lua plugin
     and the lua engine, so we cannot call it directly */
  WpMainContext *wp_ctx =
      wp_core_get_main_context (core);
  wp_context_idle_add (WP_CONTEXT (wp_ctx),
      NULL, G_SOURCE_FUNC (core_disconnect), core, NULL);
  return 0;
}

static void
load_component_done (GClosure * closure, GError * error)
{
  GValue val = G_VALUE_INIT;

  if (error) {
    g_value_init (&val, G_TYPE_ERROR);
    g_value_take_boxed (&val, error);
    g_closure_invoke (closure, NULL, 1, &val, NULL);
    g_value_unset (&val);
  } else {
    g_closure_invoke (closure, NULL, 0, NULL, NULL);
  }
  g_closure_invalidate (closure);
  g_closure_unref (closure);
}

static void
on_component_loaded (WpCore * core, GAsyncResult * res, GClosure * closure)
{
  GError *error = NULL;

  wp_core_load_component_finish (core, res, &error);
  load_component_done (closure, error);
}

static int
core_load_component (lua_State *L)
{
  WpCore *core = get_wp_core (L);
  const gchar *name = luaL_checkstring (L, 1);
  const gchar *type = luaL_checkstring (L, 2);
  WpSpaJson *args = NULL;
  int cb_idx = 3;

  if (lua_gettop (L) > 3) {
    if (!lua_isnil (L, 3))
      args = wplua_checkboxed (L, 3, WP_TYPE_SPA_JSON);
    cb_idx = 4;
  }
  luaL_checktype (L, cb_idx, LUA_TFUNCTION);

  g_autoptr (WpProperties) p =
      wp_connection_get_properties (wp_core_get_connection (core));
  GClosure *closure = wplua_function_to_closure (L, cb_idx);
  g_closure_ref (closure);
  g_closure_sink (closure);

  if (!g_strcmp0 (wp_properties_get (p, "wireplumber.daemon"), "true")) {
    load_component_done (closure, g_error_new (WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_OPERATION_FAILED,
        "components cannot be loaded from scripts in the wireplumber daemon"));
    return 0;
  }

  wp_core_load_component (core, name, type, args, NULL, NULL,
      (GAsyncReadyCallback) on_component_loaded, closure);
  return 0;
}

static int
core_test_feature (lua_State *L)
{
  WpCore *core = get_wp_core(L);
  const char *f = luaL_checkstring (L, 1);
  lua_pushboolean (L,
      wp_registry_test_feature (wp_core_get_registry (core), f));
  return 1;
}

static int
update_connection_properties (lua_State *L, WpConnection *connection, int idx)
{
  WpProperties *props = NULL;
  if (lua_istable (L, idx))
    props = wplua_table_to_properties (L, idx);
  else
    props = wp_properties_ref (wplua_checkboxed (L, idx, WP_TYPE_PROPERTIES));

  wp_connection_update_properties (connection, props);
  return 0;
}

static int
core_update_properties (lua_State *L)
{
  return update_connection_properties (L,
      wp_core_get_connection (get_wp_core (L)), 1);
}

static int
core_get_main_context (lua_State *L)
{
  wplua_pushobject (L, g_object_ref (wp_core_get_main_context (get_wp_core (L))));
  return 1;
}

static int
core_get_connection (lua_State *L)
{
  wplua_pushobject (L, g_object_ref (wp_core_get_connection (get_wp_core (L))));
  return 1;
}

static const luaL_Reg core_funcs[] = {
  { "get_properties", core_get_properties },
  { "get_info", core_get_info },
  { "get_vm_type", core_get_vm_type },
  { "get_own_bound_id", core_get_own_bound_id },
  { "idle_add", core_idle_add },
  { "timeout_add", core_timeout_add },
  { "sync", core_sync },
  { "quit", core_quit },
  { "load_component", core_load_component },
  { "test_feature", core_test_feature },
  { "update_properties", core_update_properties },
  { "get_main_context", core_get_main_context },
  { "get_connection", core_get_connection },
  { NULL, NULL }
};

/* WpContext */

static int
push_core_or_nil (lua_State *L, WpCore *core)
{
  if (core)
    wplua_pushobject (L, core);
  else
    lua_pushnil (L);
  return 1;
}

static int
push_spa_json_or_nil (lua_State *L, WpSpaJson *json)
{
  if (json)
    wplua_pushboxed (L, WP_TYPE_SPA_JSON, wp_spa_json_ref (json));
  else
    lua_pushnil (L);
  return 1;
}

static int
context_get_core (lua_State *L)
{
  WpContext *self = wplua_checkobject (L, 1, WP_TYPE_CONTEXT);
  return push_core_or_nil (L, wp_context_get_core (self));
}

static int
context_get_spa_libs (lua_State *L)
{
  WpContext *self = wplua_checkobject (L, 1, WP_TYPE_CONTEXT);
  return push_spa_json_or_nil (L, wp_context_get_spa_libs (self));
}

static int
context_get_modules (lua_State *L)
{
  WpContext *self = wplua_checkobject (L, 1, WP_TYPE_CONTEXT);
  return push_spa_json_or_nil (L, wp_context_get_modules (self));
}

static int
context_get_properties (lua_State *L)
{
  WpContext *self = wplua_checkobject (L, 1, WP_TYPE_CONTEXT);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, wp_context_get_properties (self));
  return 1;
}

static int
context_get_vm_type (lua_State *L)
{
  WpContext *self = wplua_checkobject (L, 1, WP_TYPE_CONTEXT);
  g_autofree gchar *vm = wp_context_get_vm_type (self);
  lua_pushstring (L, vm);
  return 1;
}

static int
context_idle_add (lua_State *L)
{
  return idle_add_on_context (L, wplua_checkobject (L, 1, WP_TYPE_CONTEXT), 2);
}

static int
context_timeout_add (lua_State *L)
{
  return timeout_add_on_context (L,
      wplua_checkobject (L, 1, WP_TYPE_CONTEXT), 2);
}

static const luaL_Reg context_methods[] = {
  { "get_core", context_get_core },
  { "get_spa_libs", context_get_spa_libs },
  { "get_modules", context_get_modules },
  { "get_properties", context_get_properties },
  { "get_vm_type", context_get_vm_type },
  { "idle_add", context_idle_add },
  { "timeout_add", context_timeout_add },
  { NULL, NULL }
};

/* WpMainContext */

static int
main_context_get_connection (lua_State *L)
{
  WpMainContext *self = wplua_checkobject (L, 1, WP_TYPE_MAIN_CONTEXT);
  wplua_pushobject (L, g_object_ref (wp_main_context_get_connection (self)));
  return 1;
}

static const luaL_Reg main_context_methods[] = {
  { "get_connection", main_context_get_connection },
  { NULL, NULL }
};

/* WpConnection */

static int
connection_get_core (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  return push_core_or_nil (L, wp_connection_get_core (self));
}

static int
connection_get_own_bound_id (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  lua_pushinteger (L, wp_connection_get_own_bound_id (self));
  return 1;
}

static int
connection_get_remote_cookie (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  lua_pushinteger (L, wp_connection_get_remote_cookie (self));
  return 1;
}

static int
connection_get_remote_name (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  lua_pushstring (L, wp_connection_get_remote_name (self));
  return 1;
}

static int
connection_get_remote_user_name (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  lua_pushstring (L, wp_connection_get_remote_user_name (self));
  return 1;
}

static int
connection_get_remote_host_name (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  lua_pushstring (L, wp_connection_get_remote_host_name (self));
  return 1;
}

static int
connection_get_remote_version (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  lua_pushstring (L, wp_connection_get_remote_version (self));
  return 1;
}

static int
connection_get_remote_properties (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES,
      wp_connection_get_remote_properties (self));
  return 1;
}

static int
connection_get_properties (lua_State *L)
{
  WpConnection *self = wplua_checkobject (L, 1, WP_TYPE_CONNECTION);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, wp_connection_get_properties (self));
  return 1;
}

static int
connection_update_properties (lua_State *L)
{
  return update_connection_properties (L,
      wplua_checkobject (L, 1, WP_TYPE_CONNECTION), 2);
}

static int
connection_sync (lua_State *L)
{
  return sync_connection (L, wplua_checkobject (L, 1, WP_TYPE_CONNECTION), 2);
}

static const luaL_Reg connection_methods[] = {
  { "get_core", connection_get_core },
  { "get_own_bound_id", connection_get_own_bound_id },
  { "get_remote_cookie", connection_get_remote_cookie },
  { "get_remote_name", connection_get_remote_name },
  { "get_remote_user_name", connection_get_remote_user_name },
  { "get_remote_host_name", connection_get_remote_host_name },
  { "get_remote_version", connection_get_remote_version },
  { "get_remote_properties", connection_get_remote_properties },
  { "get_properties", connection_get_properties },
  { "update_properties", connection_update_properties },
  { "sync", connection_sync },
  { NULL, NULL }
};

/* WpLog */

typedef WpLogTopic WpLuaLogTopic;

static WpLuaLogTopic *
wp_lua_log_topic_new (const char *name)
{
  WpLuaLogTopic *topic = g_new0 (WpLuaLogTopic, 1);
  topic->topic_name = g_ref_string_new (name);
  wp_log_topic_register (topic);
  return topic;
}

static WpLuaLogTopic *
wp_lua_log_topic_copy (WpLuaLogTopic *topic)
{
  WpLuaLogTopic *copy = g_new0 (WpLuaLogTopic, 1);
  copy->topic_name = g_ref_string_acquire ((char *) topic->topic_name);
  wp_log_topic_register (copy);
  return copy;
}

static void
wp_lua_log_topic_free (WpLuaLogTopic *topic)
{
  wp_log_topic_unregister (topic);
  g_ref_string_release ((char *) topic->topic_name);
  g_free (topic);
}

G_DEFINE_BOXED_TYPE (WpLuaLogTopic, wp_lua_log_topic, wp_lua_log_topic_copy,
    wp_lua_log_topic_free)

static int
log_log (lua_State *L, GLogLevelFlags lvl)
{
  lua_Debug ar = {0};
  const gchar *message;
  gchar line_str[11];
  gconstpointer instance = NULL;
  GType type = G_TYPE_INVALID;
  int index = 1;
  WpLogTopic *topic = log_topic_lua_scripting;

  /* if called with log topic object */
  if (lua_istable (L, index)) {
    if (lua_getmetatable (L, index)) {
      lua_getfield (L, -1, "__topic");
      if (wplua_isboxed (L, -1, wp_lua_log_topic_get_type ())) {
        topic = wplua_toboxed (L, -1);
      }
      lua_pop (L, 2);
    }
    index++;
  }

  if (!wp_log_topic_is_enabled (topic, lvl))
    return 0;

  g_warn_if_fail (lua_getstack (L, 1, &ar) == 1);
  g_warn_if_fail (lua_getinfo (L, "nSl", &ar) == 1);

  if (wplua_isobject (L, index, G_TYPE_OBJECT)) {
    instance = wplua_toobject (L, index);
    type = G_TYPE_FROM_INSTANCE (instance);
    index++;
  }
  else if (wplua_isboxed (L, index, G_TYPE_BOXED)) {
    instance = wplua_toboxed (L, index);
    type = wplua_gvalue_userdata_type (L, index);
    index++;
  }

  message = luaL_checkstring (L, index);
  snprintf (line_str, 11, "%d", ar.currentline);
  ar.name = ar.name ? ar.name : "chunk";

  wp_logt_checked (topic, lvl,
      ar.source, line_str, ar.name, type, instance, "%s", message);
  return 0;
}

static int
log_warning (lua_State *L) { return log_log (L, G_LOG_LEVEL_WARNING); }

static int
log_notice (lua_State *L) { return log_log (L, G_LOG_LEVEL_MESSAGE); }

static int
log_info (lua_State *L) { return log_log (L, G_LOG_LEVEL_INFO); }

static int
log_debug (lua_State *L) { return log_log (L, G_LOG_LEVEL_DEBUG); }

static int
log_trace (lua_State *L) { return log_log (L, WP_LOG_LEVEL_TRACE); }

static const luaL_Reg log_obj_funcs[] = {
  { "warning", log_warning },
  { "notice", log_notice },
  { "info", log_info },
  { "debug", log_debug },
  { "trace", log_trace },
  { NULL, NULL }
};

static int
log_open_topic (lua_State *L)
{
  const char *name = luaL_checkstring (L, 1);
  WpLuaLogTopic *topic = wp_lua_log_topic_new (name);

  lua_newtable (L); // empty table
  lua_newtable (L); // metatable
  luaL_newlib (L, log_obj_funcs);
  lua_setfield (L, -2, "__index");
  wplua_pushboxed (L, wp_lua_log_topic_get_type (), topic);
  lua_setfield (L, -2, "__topic");
  lua_setmetatable (L, -2);
  return 1;
}

static const luaL_Reg log_funcs[] = {
  { "open_topic", log_open_topic },
  { "warning", log_warning },
  { "notice", log_notice },
  { "info", log_info },
  { "debug", log_debug },
  { "trace", log_trace },
  { NULL, NULL }
};

/* WpPlugin */

static int
plugin_find (lua_State *L)
{
  const char *name = luaL_checkstring (L, 1);
  WpPlugin *plugin = wp_plugin_find (get_wp_core (L), name);
  if (plugin)
    wplua_pushobject (L, plugin);
  else
    lua_pushnil (L);
  return 1;
}

static const luaL_Reg plugin_funcs[] = {
  { "find", plugin_find },
  { NULL, NULL }
};

/* WpObject */

static void
object_activate_done (WpObject *o, GAsyncResult * res, GClosure * closure)
{
  g_autoptr (GError) error = NULL;
  GValue val[2] = { G_VALUE_INIT, G_VALUE_INIT };
  int n_vals = 1;

  if (!wp_object_activate_finish (o, res, &error)) {
    wp_debug_object (o, "%s", error->message);
    if (closure) {
      g_value_init (&val[1], G_TYPE_ERROR);
      g_value_set_boxed (&val[1], error);
      n_vals = 2;
    }
  }
  if (closure) {
    g_value_init_from_instance (&val[0], o);
    g_closure_invoke (closure, NULL, n_vals, val, NULL);
    g_value_unset (&val[0]);
    g_value_unset (&val[1]);
    g_closure_invalidate (closure);
    g_closure_unref (closure);
  }
}

static int
object_activate (lua_State *L)
{
  WpObject *o = wplua_checkobject (L, 1, WP_TYPE_OBJECT);
  WpObjectFeatures features = luaL_checkinteger (L, 2);
  GClosure * closure = luaL_opt (L, wplua_checkclosure, 3, NULL);
  GObject *owner = wplua_get_owner (L);

  if (WP_IS_LUA_SCRIPT (owner))
    wp_lua_script_add_activated_object (WP_LUA_SCRIPT (owner), o);

  if (closure)
    g_closure_sink (g_closure_ref (closure));
  wp_object_activate (o, features, NULL,
      (GAsyncReadyCallback) object_activate_done, closure);
  return 0;
}

static int
object_deactivate (lua_State *L)
{
  WpObject *o = wplua_checkobject (L, 1, WP_TYPE_OBJECT);
  WpObjectFeatures features = luaL_checkinteger (L, 2);
  wp_object_deactivate (o, features);
  return 0;
}

static int
object_get_active_features (lua_State *L)
{
  WpObject *o = wplua_checkobject (L, 1, WP_TYPE_OBJECT);
  WpObjectFeatures features = wp_object_get_active_features (o);
  lua_pushinteger (L, features);
  return 1;
}

static int
object_get_supported_features (lua_State *L)
{
  WpObject *o = wplua_checkobject (L, 1, WP_TYPE_OBJECT);
  WpObjectFeatures features = wp_object_get_supported_features (o);
  lua_pushinteger (L, features);
  return 1;
}

static const luaL_Reg object_methods[] = {
  { "activate", object_activate },
  { "deactivate", object_deactivate },
  { "get_active_features", object_get_active_features },
  { "get_supported_features", object_get_supported_features },
  { NULL, NULL }
};

/* WpProxy */

static int
proxy_get_interface_type (lua_State *L)
{
  WpProxy * p = wplua_checkobject (L, 1, WP_TYPE_PROXY);
  guint32 version = 0;
  const gchar *type = wp_proxy_get_interface_type (p, &version);
  lua_pushstring (L, type);
  lua_pushinteger (L, version);
  return 2;
}

static const luaL_Reg proxy_methods[] = {
  { "get_interface_type", proxy_get_interface_type },
  { NULL, NULL }
};

/* WpGlobalProxy */

static int
global_proxy_request_destroy (lua_State *L)
{
  WpGlobalProxy * p = wplua_checkobject (L, 1, WP_TYPE_GLOBAL_PROXY);
  wp_global_proxy_request_destroy (p);
  return 0;
}

static const luaL_Reg global_proxy_methods[] = {
  { "request_destroy", global_proxy_request_destroy },
  { NULL, NULL }
};

/* WpIterator */

static int
iterator_next (lua_State *L)
{
  WpIterator *it = wplua_checkboxed (L, 1, WP_TYPE_ITERATOR);
  g_auto (GValue) v = G_VALUE_INIT;
  if (it && wp_iterator_next (it, &v)) {
    return wplua_gvalue_to_lua (L, &v);
  } else {
    lua_pushnil (L);
    return 1;
  }
}

static int
push_wpiterator (lua_State *L, WpIterator *it)
{
  lua_pushcfunction (L, iterator_next);
  wplua_pushboxed (L, WP_TYPE_ITERATOR, it);
  return 2;
}

static int
iterator_reset (lua_State *L)
{
  WpIterator *it = wplua_checkboxed (L, 1, WP_TYPE_ITERATOR);
  wp_iterator_reset (it);
  return 0;
}

static int
iterator_iterate (lua_State *L)
{
  WpIterator *it = wplua_checkboxed (L, 1, WP_TYPE_ITERATOR);
  return push_wpiterator (L, wp_iterator_ref (it));
}

static const luaL_Reg iterator_funcs[] = {
  { "next", iterator_next },
  { "reset", iterator_reset },
  { "iterate", iterator_iterate },
  { NULL, NULL }
};

/* Settings WpIterator */

static int
settings_iterator_next (lua_State *L)
{
  WpIterator *it = wplua_checkboxed (L, 1, WP_TYPE_ITERATOR);
  g_auto (GValue) item = G_VALUE_INIT;
  if (wp_iterator_next (it, &item)) {
    WpSettingsItem *si = g_value_get_boxed (&item);
    const gchar *k = wp_settings_item_get_key (si);
    WpSpaJson *v = wp_settings_item_get_value (si);
    lua_pushstring (L, k);
    wplua_pushboxed (L, WP_TYPE_SPA_JSON, v);
    return 2;
  } else {
    lua_pushnil (L);
    return 1;
  }
}

static int
push_settings_wpiterator (lua_State *L, WpIterator *it)
{
  lua_pushcfunction (L, settings_iterator_next);
  wplua_pushboxed (L, WP_TYPE_ITERATOR, it);
  return 2;
}

/* Metadata WpIterator */

static int
metadata_iterator_next (lua_State *L)
{
  WpIterator *it = wplua_checkboxed (L, 1, WP_TYPE_ITERATOR);
  g_auto (GValue) item = G_VALUE_INIT;
  if (wp_iterator_next (it, &item)) {
    WpMetadataItem *mi = g_value_get_boxed (&item);
    guint32 s = wp_metadata_item_get_subject (mi);
    const gchar *k = wp_metadata_item_get_key (mi);
    const gchar *t = wp_metadata_item_get_value_type (mi);
    const gchar *v = wp_metadata_item_get_value (mi);
    lua_pushinteger (L, s);
    lua_pushstring (L, k);
    lua_pushstring (L, t);
    lua_pushstring (L, v);
    return 4;
  } else {
    lua_pushnil (L);
    return 1;
  }
}

static int
push_metadata_wpiterator (lua_State *L, WpIterator *it)
{
  lua_pushcfunction (L, metadata_iterator_next);
  wplua_pushboxed (L, WP_TYPE_ITERATOR, it);
  return 2;
}

/* WpObjectInterest */

static GVariant *
constraint_value_to_variant (lua_State *L, int idx)
{
  switch (lua_type (L, idx)) {
  case LUA_TBOOLEAN:
    return g_variant_new_boolean (lua_toboolean (L, idx));
  case LUA_TSTRING:
    return g_variant_new_string (lua_tostring (L, idx));
  case LUA_TNUMBER:
    if (lua_isinteger (L, idx))
      return g_variant_new_int64 (lua_tointeger (L, idx));
    else
      return g_variant_new_double (lua_tonumber (L, idx));
  default:
    return NULL;
  }
}

static void
object_interest_new_add_constraint (lua_State *L, GType type,
    WpObjectInterest *interest)
{
  int constraint_idx;
  WpConstraintType ctype;
  const gchar *subject;
  WpConstraintVerb verb;
  GVariant *value = NULL;

  constraint_idx = lua_absindex (L, -1);

  /* verify this is a Constraint{} */
  if (lua_type (L, constraint_idx) != LUA_TTABLE) {
    luaL_error (L, "Interest: expected Constraint at index %d",
        lua_tointeger (L, -2));
  }

  if (luaL_getmetafield (L, constraint_idx, "__name") == LUA_TNIL ||
      g_strcmp0 (lua_tostring (L, -1), "Constraint") != 0) {
    luaL_error (L, "Interest: expected Constraint at index %d",
        lua_tointeger (L, -2));
  }
  lua_pop (L, 1);

  /* get the constraint type */
  lua_pushliteral (L, "type");
  if (lua_gettable (L, constraint_idx) == LUA_TNUMBER)
    ctype = lua_tointeger (L, -1);
  else
    ctype = WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY;
  lua_pop (L, 1);

  /* get t[1] (the subject) and t[2] (the verb) */
  lua_geti (L, constraint_idx, 1);
  subject = lua_tostring (L, -1);

  lua_geti (L, constraint_idx, 2);
  verb = lua_tostring (L, -1)[0];

  switch (verb) {
  case WP_CONSTRAINT_VERB_EQUALS:
  case WP_CONSTRAINT_VERB_NOT_EQUALS:
  case WP_CONSTRAINT_VERB_MATCHES:
  case WP_CONSTRAINT_VERB_REGEX:
  case WP_CONSTRAINT_VERB_NOT_REGEX: {
    lua_geti (L, constraint_idx, 3);
    value = constraint_value_to_variant (L, -1);
    if (G_UNLIKELY (!value))
      luaL_error (L, "Constraint: bad value type");
    break;
  }
  case WP_CONSTRAINT_VERB_IN_RANGE: {
    GVariant *values[2];
    lua_geti (L, constraint_idx, 3);
    lua_geti (L, constraint_idx, 4);
    values[0] = constraint_value_to_variant (L, -2);
    values[1] = constraint_value_to_variant (L, -1);
    if (G_UNLIKELY (!values[0] || !values[1])) {
      g_clear_pointer (&values[0], g_variant_unref);
      g_clear_pointer (&values[1], g_variant_unref);
      luaL_error (L, "Constraint: bad value type");
    }
    value = g_variant_new_tuple (values, 2);
    break;
  }
  case WP_CONSTRAINT_VERB_IN_LIST: {
    GPtrArray *values =
        g_ptr_array_new_with_free_func ((GDestroyNotify) g_variant_unref);
    int i = 3;
    while (lua_geti (L, constraint_idx, i++) != LUA_TNIL) {
      GVariant *tmp = constraint_value_to_variant (L, -1);
      if (G_UNLIKELY (!tmp)) {
        g_ptr_array_unref (values);
        luaL_error (L, "Constraint: bad value type");
      }
      g_ptr_array_add (values, g_variant_ref_sink (tmp));
      lua_pop (L, 1);
    }
    value = g_variant_new_tuple ((GVariant **) values->pdata, values->len);
    g_ptr_array_unref (values);
    break;
  }
  default:
    break;
  }

  wp_object_interest_add_constraint (interest, ctype, subject, verb, value);
  lua_settop (L, constraint_idx);
}

static void
object_interest_new_add_association (lua_State *L,
    WpObjectInterest *interest, gboolean referenced)
{
  int association_idx = lua_absindex (L, -1);

  lua_geti (L, association_idx, 1);
  lua_geti (L, association_idx, 2);
  if (!(referenced ? wp_object_interest_add_referenced :
          wp_object_interest_add_associated) (interest, lua_tostring (L, -2),
          wp_object_interest_ref (
              wplua_checkboxed (L, -1, WP_TYPE_OBJECT_INTEREST))))
    luaL_error (L, "failed to add an association to the Interest");
  lua_settop (L, association_idx);
}

static GType
parse_gtype (const gchar *str)
{
  g_autofree gchar *typestr = NULL;
  GType res = G_TYPE_INVALID;

  g_return_val_if_fail (str, res);

  /* "device" -> "WpDevice" */
  typestr = g_strdup_printf ("Wp%s", str);
  if (typestr[2] != 0) {
    typestr[2] = g_ascii_toupper (typestr[2]);
    res = g_type_from_name (typestr);
  }

  return res;
}

static int
object_interest_new_index (lua_State *L, int idx, GType def_type)
{
  WpObjectInterest *interest = NULL;
  GType type = def_type;

  luaL_checktype (L, idx, LUA_TTABLE);

  /* type = "string" */
  lua_pushliteral (L, "type");
  if (lua_gettable (L, idx) == LUA_TSTRING) {
    type = parse_gtype (lua_tostring (L, -1));
    if (type == G_TYPE_INVALID)
      luaL_error (L, "Interest: unknown type '%s'", lua_tostring (L, -1));
  }
  else if (def_type == G_TYPE_INVALID)
    luaL_error (L, "Interest: expected 'type' as string");
  lua_pop (L, 1);

  interest = wp_object_interest_new_type (get_wp_core (L), type);
  wplua_pushboxed (L, WP_TYPE_OBJECT_INTEREST, interest);

  /* add constraints */
  lua_pushnil (L);
  while (lua_next (L, idx)) {
    /* if the key isn't "type" */
    if (!(lua_type (L, -2) == LUA_TSTRING &&
          !g_strcmp0 ("type", lua_tostring (L, -2)))) {
      const gchar *name = NULL;

      if (luaL_getmetafield (L, -1, "__name") != LUA_TNIL) {
        name = lua_tostring (L, -1);
        lua_pop (L, 1);
      }

      if (!g_strcmp0 (name, "Associated"))
        object_interest_new_add_association (L, interest, FALSE);
      else if (!g_strcmp0 (name, "Referenced"))
        object_interest_new_add_association (L, interest, TRUE);
      else
        object_interest_new_add_constraint (L, type, interest);
    }
    lua_pop (L, 1);
  }

  return 1;
}

static int
object_interest_new (lua_State *L)
{
  return object_interest_new_index (L, 1, G_TYPE_INVALID);
}

static int
object_interest_matches (lua_State *L)
{
  WpObjectInterest *interest = wplua_checkboxed (L, 1, WP_TYPE_OBJECT_INTEREST);
  gboolean matches = FALSE;

  if (wplua_isobject (L, 2, G_TYPE_OBJECT)) {
    matches = wp_object_interest_matches (interest, wplua_toobject (L, 2));
  }
  else if (lua_istable (L, 2)) {
    g_autoptr (WpProperties) props = NULL;
    if (lua_istable (L, 2))
      props = wplua_table_to_properties (L, 2);
    else
      props = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));
    matches = wp_object_interest_matches (interest, props);
  } else
    luaL_argerror (L, 2, "expected GObject or table");

  lua_pushboolean (L, matches);
  return 1;
}

static const luaL_Reg object_interest_methods[] = {
  { "matches", object_interest_matches },
  { NULL, NULL }
};

static WpObjectInterest *
get_optional_object_interest (lua_State *L, int idx, GType def_type)
{
  if (lua_isnoneornil (L, idx))
    return NULL;
  else if (lua_isuserdata (L, idx))
    return wplua_checkboxed (L, idx, WP_TYPE_OBJECT_INTEREST);
  else if (lua_istable (L, idx)) {
    object_interest_new_index (L, idx, def_type);
    return wplua_toboxed (L, -1);
  } else {
    luaL_error (L, "expected Interest or none/nil");
    return NULL;
  }
}

/* WpObjectManager */

static int
object_manager_new (lua_State *L)
{
  WpObjectManager *om;

  /* validate arguments */
  luaL_checktype (L, 1, LUA_TTABLE);

  /* push to Lua asap to have a way to unref in case of error */
  om = wp_object_manager_new (get_wp_core (L));
  wplua_pushobject (L, om);

  lua_pushnil (L);
  while (lua_next (L, 1)) {
    WpObjectInterest *interest =
        wplua_checkboxed (L, -1, WP_TYPE_OBJECT_INTEREST);
    wp_object_manager_add_interest_full (om, wp_object_interest_ref (interest));
    lua_pop (L, 1);
  }

  /* request all the features for Lua scripts to make their job easier */
  wp_object_manager_request_object_features (om,
      WP_TYPE_OBJECT, WP_OBJECT_FEATURES_ALL);

  return 1;
}

static int
object_manager_activate (lua_State *L)
{
  WpObjectManager *om = wplua_checkobject (L, 1, WP_TYPE_OBJECT_MANAGER);
  GClosure * closure = luaL_opt (L, wplua_checkclosure, 2, NULL);
  if (closure)
    g_closure_sink (g_closure_ref (closure));
  wp_object_activate (WP_OBJECT (om), WP_OBJECT_MANAGER_FEATURE_INSTALLED,
      NULL, (GAsyncReadyCallback) object_activate_done, closure);
  return 0;
}

static int
object_manager_get_n_objects (lua_State *L)
{
  WpObjectManager *om = wplua_checkobject (L, 1, WP_TYPE_OBJECT_MANAGER);
  lua_pushinteger (L, wp_object_manager_get_n_objects (om));
  return 1;
}

static int
object_manager_iterate (lua_State *L)
{
  WpObjectManager *om = wplua_checkobject (L, 1, WP_TYPE_OBJECT_MANAGER);
  WpObjectInterest *oi = get_optional_object_interest (L, 2, G_TYPE_OBJECT);
  WpIterator *it = oi ?
      wp_object_manager_new_filtered_iterator_full (om,
          wp_object_interest_ref (oi)) :
      wp_object_manager_new_iterator (om);
  return push_wpiterator (L, it);
}

static int
object_manager_lookup (lua_State *L)
{
  WpObjectManager *om = wplua_checkobject (L, 1, WP_TYPE_OBJECT_MANAGER);
  WpObjectInterest *oi = get_optional_object_interest (L, 2, G_TYPE_OBJECT);
  WpObject *o = oi ?
      wp_object_manager_lookup_full (om, wp_object_interest_ref (oi)) :
      wp_object_manager_lookup (om, G_TYPE_OBJECT, NULL);
  if (o) {
    wplua_pushobject (L, o);
    return 1;
  }
  return 0;
}

static const luaL_Reg object_manager_methods[] = {
  { "activate", object_manager_activate },
  { "get_n_objects", object_manager_get_n_objects },
  { "iterate", object_manager_iterate },
  { "lookup", object_manager_lookup },
  { NULL, NULL }
};

/* WpMetadata */

static int
metadata_iterate (lua_State *L)
{
  WpMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_METADATA);
  lua_Integer subject = luaL_checkinteger (L, 2);
  WpIterator *it = wp_metadata_new_iterator (metadata, subject);
  return push_metadata_wpiterator (L, it);
}

static int
metadata_find (lua_State *L)
{
  WpMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_METADATA);
  lua_Integer subject = luaL_checkinteger (L, 2);
  const char *key = luaL_checkstring (L, 3), *v = NULL, *t = NULL;
  v = wp_metadata_find (metadata, subject, key, &t);
  lua_pushstring (L, v);
  lua_pushstring (L, t);
  return 2;
}

static void
metadata_set_done (WpMetadata *m, GAsyncResult * res, GClosure * closure)
{
  g_autoptr (GError) error = NULL;
  GValue val[2] = { G_VALUE_INIT, G_VALUE_INIT };
  int n_vals = 1;

  if (!wp_metadata_change_finish (m, res, &error)) {
    if (!closure) {
      wp_warning_object (m, "%s", error->message);
      return;
    }
    wp_debug_object (m, "%s", error->message);
    g_value_init (&val[1], G_TYPE_ERROR);
    g_value_set_boxed (&val[1], error);
    n_vals = 2;
  }
  if (!closure)
    return;
  g_value_init_from_instance (&val[0], m);
  g_closure_invoke (closure, NULL, n_vals, val, NULL);
  g_value_unset (&val[0]);
  g_value_unset (&val[1]);
  g_closure_invalidate (closure);
  g_closure_unref (closure);
}

static int
metadata_set (lua_State *L)
{
  WpMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_METADATA);
  lua_Integer subject = luaL_checkinteger (L, 2);
  const char *key = luaL_opt (L, luaL_checkstring, 3, NULL);
  const char *type = luaL_opt (L, luaL_checkstring, 4, NULL);
  const char *value = luaL_opt (L, luaL_checkstring, 5, NULL);
  GClosure * closure = luaL_opt (L, wplua_checkclosure, 6, NULL);
  if (closure)
    g_closure_sink (g_closure_ref (closure));
  wp_metadata_set (metadata, subject, key, type, value, NULL,
      (GAsyncReadyCallback) metadata_set_done, closure);
  return 0;
}

static const luaL_Reg metadata_methods[] = {
  { "iterate", metadata_iterate },
  { "find", metadata_find },
  { "set", metadata_set },
  { NULL, NULL }
};

/* WpImplMetadata */

static int
impl_metadata_new (lua_State *L)
{
  const char *name = luaL_checkstring (L, 1);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    properties = wp_properties_ref (wplua_checkboxed (L, 2,
        WP_TYPE_PROPERTIES));

  WpImplMetadata *m = wp_impl_metadata_new_full (get_wp_core (L),
      name, properties);
  if (m)
    wplua_pushobject (L, m);
  return m ? 1 : 0;
}

static int
impl_metadata_iterate (lua_State *L)
{
  WpImplMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_IMPL_METADATA);
  lua_Integer subject = luaL_checkinteger (L, 2);
  WpIterator *it = wp_impl_metadata_new_iterator (metadata, subject);
  return push_metadata_wpiterator (L, it);
}

static int
impl_metadata_find (lua_State *L)
{
  WpImplMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_IMPL_METADATA);
  lua_Integer subject = luaL_checkinteger (L, 2);
  const char *key = luaL_checkstring (L, 3), *v = NULL, *t = NULL;
  v = wp_impl_metadata_find (metadata, subject, key, &t);
  lua_pushstring (L, v);
  lua_pushstring (L, t);
  return 2;
}

static int
impl_metadata_set (lua_State *L)
{
  WpImplMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_IMPL_METADATA);
  lua_Integer subject = luaL_checkinteger (L, 2);
  const char *key = luaL_opt (L, luaL_checkstring, 3, NULL);
  const char *type = luaL_opt (L, luaL_checkstring, 4, NULL);
  const char *value = luaL_opt (L, luaL_checkstring, 5, NULL);
  wp_impl_metadata_set (metadata, subject, key, type, value);
  return 0;
}

static int
impl_metadata_clear (lua_State *L)
{
  WpImplMetadata *metadata = wplua_checkobject (L, 1, WP_TYPE_IMPL_METADATA);
  wp_impl_metadata_clear (metadata);
  return 0;
}

static const luaL_Reg impl_metadata_methods[] = {
  { "iterate", impl_metadata_iterate },
  { "find", impl_metadata_find },
  { "set", impl_metadata_set },
  { "clear", impl_metadata_clear },
  { NULL, NULL }
};

/* Device */

static int
device_new (lua_State *L)
{
  const char *factory = luaL_checkstring (L, 1);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    properties = wp_properties_ref (wplua_checkboxed (L, 2,
        WP_TYPE_PROPERTIES));

  WpDevice *d = wp_device_new_from_factory (get_wp_core (L),
      factory, properties);
  if (d)
    wplua_pushobject (L, d);
  return d ? 1 : 0;
}

/* WpSpaDevice */

static int
spa_device_new (lua_State *L)
{
  const char *factory = luaL_checkstring (L, 1);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    properties = wp_properties_ref (wplua_checkboxed (L, 2,
        WP_TYPE_PROPERTIES));

  WpSpaDevice *d = wp_spa_device_new_from_spa_factory (get_wp_core (L),
      factory, properties);
  if (d)
    wplua_pushobject (L, d);
  return d ? 1 : 0;
}

static int
spa_device_iterate_params (lua_State *L)
{
  WpSpaDevice *device = wplua_checkobject (L, 1, WP_TYPE_SPA_DEVICE);
  const gchar *id = luaL_checkstring (L, 2);
  WpSpaPod *filter = NULL;
  if (!lua_isnone (L, 3) && !lua_isnil (L, 3))
    filter = wplua_checkboxed (L, 3, WP_TYPE_SPA_POD);
  WpIterator *it = wp_spa_device_enum_params_sync (device, id, filter);
  return push_wpiterator (L, it);
}

static int
spa_device_set_param (lua_State *L)
{
  WpSpaDevice *device = wplua_checkobject (L, 1, WP_TYPE_SPA_DEVICE);
  const gchar *id = luaL_checkstring (L, 2);
  WpSpaPod *pod = wplua_checkboxed (L, 3, WP_TYPE_SPA_POD);
  lua_pushinteger (L, wp_spa_device_set_param (device, id, 0,
      wp_spa_pod_ref (pod)));
  return 1;
}

static int
spa_device_iterate_managed_objects (lua_State *L)
{
  WpSpaDevice *device = wplua_checkobject (L, 1, WP_TYPE_SPA_DEVICE);
  WpIterator *it = wp_spa_device_new_managed_object_iterator (device);
  return push_wpiterator (L, it);
}

static int
spa_device_get_managed_object (lua_State *L)
{
  WpSpaDevice *device = wplua_checkobject (L, 1, WP_TYPE_SPA_DEVICE);
  guint id = luaL_checkinteger (L, 2);
  GObject *obj = wp_spa_device_get_managed_object (device, id);
  if (obj)
    wplua_pushobject (L, obj);
  return obj ? 1 : 0;
}

static int
spa_device_store_managed_object (lua_State *L)
{
  WpSpaDevice *device = wplua_checkobject (L, 1, WP_TYPE_SPA_DEVICE);
  guint id = luaL_checkinteger (L, 2);
  GObject *obj = (lua_type (L, 3) != LUA_TNIL) ?
      g_object_ref (wplua_checkobject (L, 3, G_TYPE_OBJECT)) : NULL;

  wp_spa_device_store_managed_object (device, id, obj);
  return 0;
}

static int
spa_device_set_managed_pending (lua_State *L)
{
  WpSpaDevice *device = wplua_checkobject (L, 1, WP_TYPE_SPA_DEVICE);
  guint id = luaL_checkinteger (L, 2);
  wp_spa_device_set_managed_pending (device, id);
  return 0;
}

static const luaL_Reg spa_device_methods[] = {
  { "iterate_params", spa_device_iterate_params },
  { "set_param", spa_device_set_param },
  { "iterate_managed_objects", spa_device_iterate_managed_objects },
  { "get_managed_object", spa_device_get_managed_object },
  { "store_managed_object", spa_device_store_managed_object },
  { "set_managed_pending", spa_device_set_managed_pending },
  { NULL, NULL }
};

/* Node */

static int
node_new (lua_State *L)
{
  const char *factory = luaL_checkstring (L, 1);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    properties = wp_properties_ref (
        wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  WpNode *d = wp_node_new_from_factory (get_wp_core (L),
      factory, properties);
  if (d)
    wplua_pushobject (L, d);
  return d ? 1 : 0;
}

static int
node_get_state (lua_State *L)
{
  WpNode *node = wplua_checkobject (L, 1, WP_TYPE_NODE);
  const gchar *error = NULL;
  WpNodeState state = wp_node_get_state (node, &error);
  wplua_enum_to_lua (L, state, WP_TYPE_NODE_STATE);
  lua_pushstring (L, error ? error : "");
  return 2;
}

static int
node_get_n_input_ports (lua_State *L)
{
  WpNode *node = wplua_checkobject (L, 1, WP_TYPE_NODE);
  guint max = 0;
  guint ports = wp_node_get_n_input_ports (node, &max);
  lua_pushinteger (L, ports);
  lua_pushinteger (L, max);
  return 2;
}

static int
node_get_n_output_ports (lua_State *L)
{
  WpNode *node = wplua_checkobject (L, 1, WP_TYPE_NODE);
  guint max = 0;
  guint ports = wp_node_get_n_output_ports (node, &max);
  lua_pushinteger (L, ports);
  lua_pushinteger (L, max);
  return 2;
}

static int
node_send_command (lua_State *L)
{
  WpNode *node = wplua_checkobject (L, 1, WP_TYPE_NODE);
  const char *command = luaL_checkstring (L, 2);
  lua_pushinteger (L, wp_node_send_command (node, command));
  return 1;
}

static const luaL_Reg node_methods[] = {
  { "get_state", node_get_state },
  { "get_n_input_ports", node_get_n_input_ports },
  { "get_n_output_ports", node_get_n_output_ports },
  { "send_command", node_send_command },
  { NULL, NULL }
};

/* ImplNode */

static int
impl_node_new (lua_State *L)
{
  const char *factory = luaL_checkstring (L, 1);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    properties = wp_properties_ref (wplua_checkboxed (L, 2,
        WP_TYPE_PROPERTIES));

  WpImplNode *d = wp_impl_node_new_from_pw_factory (get_wp_core (L),
     factory, properties);
  if (d)
    wplua_pushobject (L, d);
  return d ? 1 : 0;
}

/* Port */

static int
port_get_direction (lua_State *L)
{
  WpPort *port = wplua_checkobject (L, 1, WP_TYPE_PORT);
  WpDirection direction = wp_port_get_direction (port);
  wplua_enum_to_lua (L, direction, WP_TYPE_DIRECTION);
  return 1;
}

static const luaL_Reg port_methods[] = {
  { "get_direction", port_get_direction },
  { NULL, NULL }
};

/* Link */

static int
link_new (lua_State *L)
{
  const char *factory = luaL_checkstring (L, 1);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    properties = wp_properties_ref (wplua_checkboxed (L, 2,
        WP_TYPE_PROPERTIES));

  WpLink *l = wp_link_new_from_factory (get_wp_core (L), factory, properties);
  if (l)
    wplua_pushobject (L, l);
  return l ? 1 : 0;
}

/* WpStream */

static int
stream_get_node (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpNode *node = wp_stream_get_node (stream);
  if (node)
    wplua_pushobject (L, node);
  else
    lua_pushnil (L);
  return 1;
}

static int
stream_get_properties (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpProperties *props = wp_stream_get_properties (stream);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, props);
  return 1;
}

static int
stream_get_property (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  const char *key = luaL_checkstring (L, 2);
  const char *val = wp_stream_object_get_property (stream, key);
  lua_pushstring (L, val);
  return 1;
}

static int
stream_get_direction (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_direction (stream));
  return 1;
}

static int
stream_get_port_group (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushstring (L, wp_stream_get_port_group (stream));
  return 1;
}

static int
stream_get_creation_time (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_creation_time (stream));
  return 1;
}

static int
stream_get_node_bound_id (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_node_bound_id (stream));
  return 1;
}

static int
stream_get_kind (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_kind (stream));
  return 1;
}

static int
stream_get_shape (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_shape (stream));
  return 1;
}

static int
stream_is_compatible (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpStream *other = wplua_checkobject (L, 2, WP_TYPE_STREAM);
  gboolean enc_only = FALSE;
  lua_pushboolean (L, wp_stream_is_compatible (stream, other, &enc_only));
  lua_pushboolean (L, enc_only);
  return 2;
}

static int
stream_has_port (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  guint32 port_id = luaL_checkinteger (L, 2);
  lua_pushboolean (L, wp_stream_has_port (stream, port_id));
  return 1;
}

static int
stream_has_monitor_port (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  guint32 port_id = luaL_checkinteger (L, 2);
  lua_pushboolean (L, wp_stream_has_monitor_port (stream, port_id));
  return 1;
}

static int
stream_has_control_port (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  guint32 port_id = luaL_checkinteger (L, 2);
  lua_pushboolean (L, wp_stream_has_control_port (stream, port_id));
  return 1;
}

static int
stream_get_ports_count (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_ports_count (stream));
  return 1;
}

static int
stream_get_monitor_ports_count (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_monitor_ports_count (stream));
  return 1;
}

static int
stream_get_control_ports_count (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_control_ports_count (stream));
  return 1;
}

static int
stream_iterate_ports (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpIterator *it = wp_stream_new_ports_iterator (stream);
  return push_wpiterator (L, it);
}

static int
stream_iterate_monitor_ports (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpIterator *it = wp_stream_new_monitor_ports_iterator (stream);
  return push_wpiterator (L, it);
}

static int
stream_iterate_control_ports (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpIterator *it = wp_stream_new_control_ports_iterator (stream);
  return push_wpiterator (L, it);
}

static int
stream_get_supported_raw_format_count (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_supported_raw_format_count (stream));
  return 1;
}

static int
stream_get_supported_enc_format_count (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushinteger (L, wp_stream_get_supported_enc_format_count (stream));
  return 1;
}

static int
stream_iterate_supported_raw_formats (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpIterator *it = wp_stream_new_supported_raw_format_iterator (stream);
  return push_wpiterator (L, it);
}

static int
stream_iterate_supported_enc_formats (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpIterator *it = wp_stream_new_supported_enc_format_iterator (stream);
  return push_wpiterator (L, it);
}

static int
stream_is_exclusive (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  lua_pushboolean (L, wp_stream_is_exclusive (stream));
  return 1;
}

static int
stream_iterate_params (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  const gchar *id = luaL_checkstring (L, 2);
  WpIterator *it = wp_stream_enum_params_sync (stream, id);
  return push_wpiterator (L, it);
}

static int
stream_set_props_param (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  g_autoptr (GPtrArray) names = NULL;
  g_autoptr (GPtrArray) values = NULL;

  luaL_checktype (L, 2, LUA_TTABLE);

  /* validate first, as raising a Lua error would leak the arrays */
  lua_pushnil (L);
  while (lua_next (L, 2)) {
    if (lua_type (L, -2) != LUA_TSTRING)
      luaL_error (L, "set_props_param: the table keys must be the prop names");
    wplua_checkboxed (L, -1, WP_TYPE_SPA_POD);
    lua_pop (L, 1);
  }

  /* the strings and pods stay referenced by the table while we use them */
  names = g_ptr_array_new ();
  values = g_ptr_array_new ();
  lua_pushnil (L);
  while (lua_next (L, 2)) {
    g_ptr_array_add (names, (gpointer) lua_tostring (L, -2));
    g_ptr_array_add (values, wplua_toboxed (L, -1));
    lua_pop (L, 1);
  }

  lua_pushinteger (L, wp_stream_set_props_param_array (stream, names->len,
      (const gchar * const *) names->pdata, (WpSpaPod * const *) values->pdata));
  return 1;
}

static const luaL_Reg stream_methods[] = {
  { "get_node", stream_get_node },
  { "get_properties", stream_get_properties },
  { "get_property", stream_get_property },
  { "get_direction", stream_get_direction },
  { "get_port_group", stream_get_port_group },
  { "get_creation_time", stream_get_creation_time },
  { "get_node_bound_id", stream_get_node_bound_id },
  { "get_kind", stream_get_kind },
  { "get_shape", stream_get_shape },
  { "is_compatible", stream_is_compatible },
  { "get_supported_raw_format_count", stream_get_supported_raw_format_count },
  { "get_supported_enc_format_count", stream_get_supported_enc_format_count },
  { "iterate_supported_raw_formats", stream_iterate_supported_raw_formats },
  { "iterate_supported_enc_formats", stream_iterate_supported_enc_formats },
  { "is_exclusive", stream_is_exclusive },
  { "has_port", stream_has_port },
  { "has_monitor_port", stream_has_monitor_port },
  { "has_control_port", stream_has_control_port },
  { "get_ports_count", stream_get_ports_count },
  { "get_monitor_ports_count", stream_get_monitor_ports_count },
  { "get_control_ports_count", stream_get_control_ports_count },
  { "iterate_ports", stream_iterate_ports },
  { "iterate_monitor_ports", stream_iterate_monitor_ports },
  { "iterate_control_ports", stream_iterate_control_ports },
  { "iterate_params", stream_iterate_params },
  { "set_props_param", stream_set_props_param },
  { NULL, NULL }
};

/* WpAudioStream */

static int
audio_stream_get_ports_format (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  WpSpaPod *format = wp_audio_stream_get_ports_format (stream);
  if (format)
    wplua_pushboxed (L, WP_TYPE_SPA_POD, format);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_stream_get_ports_mode (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  const gchar *mode = wp_audio_stream_get_ports_mode (stream);
  if (mode)
    lua_pushstring (L, mode);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_stream_has_monitor_ports_enabled (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  lua_pushboolean (L, wp_audio_stream_has_monitor_ports_enabled (stream));
  return 1;
}

static int
audio_stream_is_monitorable (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  WpAudioStream *peer = lua_isnoneornil (L, 2) ? NULL :
      wplua_checkobject (L, 2, WP_TYPE_AUDIO_STREAM);
  lua_pushboolean (L, wp_audio_stream_is_monitorable (stream, peer));
  return 1;
}

static int
audio_stream_has_control_ports_enabled (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  lua_pushboolean (L, wp_audio_stream_has_control_ports_enabled (stream));
  return 1;
}

static int
audio_stream_get_ports_state (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  lua_pushinteger (L, wp_audio_stream_get_ports_state (stream));
  return 1;
}

static int
audio_stream_configure_ports (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  WpSpaPod *format = wplua_checkboxed (L, 2, WP_TYPE_SPA_POD);
  const gchar *mode = luaL_checkstring (L, 3);
  gboolean monitor = lua_toboolean (L, 4);
  gboolean control = lua_toboolean (L, 5);
  lua_pushboolean (L, wp_audio_stream_configure_ports (stream, format,
      mode, monitor, control));
  return 1;
}

static int
audio_stream_configure_ports_with_props (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  WpProperties *props = NULL;

  if (lua_isnoneornil (L, 2))
    props = NULL;
  else if (lua_istable (L, 2))
    props = wplua_table_to_properties (L, 2);
  else
    props = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  lua_pushboolean (L, wp_audio_stream_configure_ports_with_props (stream,
      props));
  return 1;
}

static int
audio_stream_configure_ports_with_stream (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  WpAudioStream *other = wplua_checkobject (L, 2, WP_TYPE_AUDIO_STREAM);
  lua_pushboolean (L, wp_audio_stream_configure_ports_with_stream (stream,
      other));
  return 1;
}

static int
audio_stream_configure_ports_for_peer (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  WpAudioStream *peer = wplua_checkobject (L, 2, WP_TYPE_AUDIO_STREAM);
  lua_pushboolean (L, wp_audio_stream_configure_ports_for_peer (stream,
      peer));
  return 1;
}

static const luaL_Reg audio_stream_methods[] = {
  { "get_ports_format", audio_stream_get_ports_format },
  { "get_ports_mode", audio_stream_get_ports_mode },
  { "has_monitor_ports_enabled", audio_stream_has_monitor_ports_enabled },
  { "is_monitorable", audio_stream_is_monitorable },
  { "has_control_ports_enabled", audio_stream_has_control_ports_enabled },
  { "get_ports_state", audio_stream_get_ports_state },
  { "configure_ports", audio_stream_configure_ports },
  { "configure_ports_with_props", audio_stream_configure_ports_with_props },
  { "configure_ports_with_stream", audio_stream_configure_ports_with_stream },
  { "configure_ports_for_peer", audio_stream_configure_ports_for_peer },
  { NULL, NULL }
};

/* WpStreamLink */

static int
stream_link_get_output_stream (lua_State *L)
{
  WpStreamLink *stream_link = wplua_checkobject (L, 1, WP_TYPE_STREAM_LINK);
  gboolean is_monitor = FALSE;
  WpStream *stream = wp_stream_link_get_output_stream (stream_link,
      &is_monitor);

  if (stream)
    wplua_pushobject (L, stream);
  else
    lua_pushnil (L);
  lua_pushboolean (L, is_monitor);
  return 2;
}

static int
stream_link_get_input_stream (lua_State *L)
{
  WpStreamLink *stream_link = wplua_checkobject (L, 1, WP_TYPE_STREAM_LINK);
  WpStream *stream = wp_stream_link_get_input_stream (stream_link);
  if (stream)
    wplua_pushobject (L, stream);
  else
    lua_pushnil (L);
  return 1;
}

static int
stream_link_get_links_count (lua_State *L)
{
  WpStreamLink *stream_link = wplua_checkobject (L, 1, WP_TYPE_STREAM_LINK);
  lua_pushinteger (L, wp_stream_link_get_links_count (stream_link));
  return 1;
}

static int
stream_link_iterate_links (lua_State *L)
{
  WpStreamLink *stream_link = wplua_checkobject (L, 1, WP_TYPE_STREAM_LINK);
  WpIterator *it = wp_stream_link_new_links_iterator (stream_link);
  return push_wpiterator (L, it);
}

static int
stream_link_reconfigure_ports (lua_State *L)
{
  WpStreamLink *stream_link = wplua_checkobject (L, 1, WP_TYPE_STREAM_LINK);
  lua_pushboolean (L, wp_stream_link_reconfigure_ports (stream_link));
  return 1;
}

static const luaL_Reg stream_link_methods[] = {
  { "get_output_stream", stream_link_get_output_stream },
  { "get_input_stream", stream_link_get_input_stream },
  { "get_links_count", stream_link_get_links_count },
  { "iterate_links", stream_link_iterate_links },
  { "reconfigure_ports", stream_link_reconfigure_ports },
  { NULL, NULL }
};

/* WpStreamManager */

static int
stream_manager_iterate_node_streams (lua_State *L)
{
  WpNode *node = wplua_checkobject (L, 1, WP_TYPE_NODE);
  g_autoptr (WpStreamManager) sm = WP_STREAM_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-manager"));
  g_autoptr (WpIterator) it = NULL;

  if (sm)
    it = wp_stream_manager_new_node_streams_iterator (sm, node);

  return push_wpiterator (L, g_steal_pointer (&it));
}

static const luaL_Reg stream_manager_methods[] = {
  { "iterate_node_streams", stream_manager_iterate_node_streams },
  { NULL, NULL }
};

/* WpStreamLinkManager */

static int
stream_link_manager_get_name (lua_State *L)
{
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  if (slm)
    lua_pushstring (L, wp_plugin_get_name (WP_PLUGIN (slm)));
  else
    lua_pushnil (L);
  return 1;
}

static int
stream_link_manager_find_link (lua_State *L)
{
  WpStream *output = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpStream *input = wplua_checkobject (L, 2, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  g_autoptr (WpStreamLink) link = NULL;

  if (slm)
    link = wp_stream_link_manager_find_link (slm, output, input);

  if (link)
    wplua_pushobject (L, g_steal_pointer (&link));
  else
    lua_pushnil (L);
  return 1;
}

static int
stream_link_manager_create_link (lua_State *L)
{
  WpStream *output = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpStream *input = wplua_checkobject (L, 2, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  g_autoptr (WpStreamLink) link = NULL;

  if (slm)
    link = wp_stream_link_manager_create_link (slm, output, input);

  if (link)
    wplua_pushobject (L, g_steal_pointer (&link));
  else
    lua_pushnil (L);
  return 1;
}

static int
stream_link_manager_link (lua_State *L)
{
  WpStream *subject = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  WpStream *target = wplua_checkobject (L, 2, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  g_autoptr (WpStreamLink) link = NULL;

  if (slm)
    link = wp_stream_link_manager_link (slm, subject, target);

  if (link)
    wplua_pushobject (L, g_steal_pointer (&link));
  else
    lua_pushnil (L);
  return 1;
}

static int
stream_link_manager_remove_link (lua_State *L)
{
  WpStreamLink *link = wplua_checkobject (L, 1, WP_TYPE_STREAM_LINK);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  if (slm)
    wp_stream_link_manager_remove_link (slm, link);
  return 0;
}

static int
stream_link_manager_unlink (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  lua_pushboolean (L, slm && wp_stream_link_manager_unlink (slm, stream));
  return 1;
}

static int
stream_link_manager_get_peers_count (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  if (slm)
    lua_pushinteger (L, wp_stream_link_manager_get_peers_count (slm, stream));
  else
    lua_pushinteger (L, 0);
  return 1;
}

static int
stream_link_manager_iterate_peers (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  g_autoptr (WpIterator) it = NULL;

  if (slm)
    it = wp_stream_link_manager_new_peers_iterator (slm, stream);

  return push_wpiterator (L, g_steal_pointer (&it));
}

static int
stream_link_manager_iterate_links (lua_State *L)
{
  WpStream *stream = wplua_checkobject (L, 1, WP_TYPE_STREAM);
  g_autoptr (WpStreamLinkManager) slm = WP_STREAM_LINK_MANAGER (
      wp_plugin_find (get_wp_core (L), "stream-link-manager"));
  g_autoptr (WpIterator) it = NULL;

  if (slm)
    it = wp_stream_link_manager_new_links_iterator (slm, stream);

  return push_wpiterator (L, g_steal_pointer (&it));
}

static const luaL_Reg stream_link_manager_methods[] = {
  { "get_name", stream_link_manager_get_name },
  { "find_link", stream_link_manager_find_link },
  { "create_link", stream_link_manager_create_link },
  { "link", stream_link_manager_link },
  { "remove_link", stream_link_manager_remove_link },
  { "unlink", stream_link_manager_unlink },
  { "get_peers_count", stream_link_manager_get_peers_count },
  { "iterate_peers", stream_link_manager_iterate_peers },
  { "iterate_links", stream_link_manager_iterate_links },
  { NULL, NULL }
};

/* WpDefaultStreams */

static int
default_streams_get_stream (lua_State *L)
{
  const gchar *media_class = luaL_checkstring (L, 1);
  g_autoptr (WpDefaultStreams) ds = WP_DEFAULT_STREAMS (
      wp_plugin_find (get_wp_core (L), "default-streams"));
  g_autoptr (WpStream) stream = NULL;

  if (ds)
    stream = wp_default_streams_get_stream (ds, media_class);

  if (stream)
    wplua_pushobject (L, g_steal_pointer (&stream));
  else
    lua_pushnil (L);
  return 1;
}

static int
default_streams_get_configured_stream (lua_State *L)
{
  const gchar *media_class = luaL_checkstring (L, 1);
  g_autoptr (WpDefaultStreams) ds = WP_DEFAULT_STREAMS (
      wp_plugin_find (get_wp_core (L), "default-streams"));
  const gchar *node_name = NULL;
  const gchar *stream_name = NULL;

  if (ds)
    wp_default_streams_get_configured_stream (ds, media_class, &node_name,
        &stream_name);

  lua_pushstring (L, node_name);
  lua_pushstring (L, stream_name);
  return 2;
}

static void
default_streams_set_done (WpDefaultStreams *ds, GAsyncResult * res,
    GClosure * closure)
{
  g_autoptr (GError) error = NULL;
  GValue val = G_VALUE_INIT;
  int n_vals = 0;

  if (!wp_default_streams_set_configured_stream_finish (ds, res, &error)) {
    if (!closure) {
      wp_warning_object (ds, "%s", error->message);
      return;
    }
    wp_debug_object (ds, "%s", error->message);
    g_value_init (&val, G_TYPE_ERROR);
    g_value_set_boxed (&val, error);
    n_vals = 1;
  }
  if (!closure)
    return;
  g_closure_invoke (closure, NULL, n_vals, &val, NULL);
  g_value_unset (&val);
  g_closure_invalidate (closure);
  g_closure_unref (closure);
}

static int
default_streams_set_configured_stream (lua_State *L)
{
  const gchar *media_class = luaL_checkstring (L, 1);
  const gchar *node_name = luaL_optstring (L, 2, NULL);
  const gchar *stream_name = luaL_optstring (L, 3, NULL);
  GClosure *closure = luaL_opt (L, wplua_checkclosure, 4, NULL);
  g_autoptr (WpDefaultStreams) ds = WP_DEFAULT_STREAMS (
      wp_plugin_find (get_wp_core (L), "default-streams"));

  if (closure)
    g_closure_sink (g_closure_ref (closure));
  if (!ds) {
    if (closure)
      g_closure_unref (closure);
    return luaL_error (L, "The default-streams plugin is not loaded");
  }
  wp_default_streams_set_configured_stream (ds, media_class, node_name,
      stream_name, NULL, (GAsyncReadyCallback) default_streams_set_done,
      closure);
  return 0;
}

static const luaL_Reg default_streams_methods[] = {
  { "get_stream", default_streams_get_stream },
  { "get_configured_stream", default_streams_get_configured_stream },
  { "set_configured_stream", default_streams_set_configured_stream },
  { NULL, NULL }
};

/* WpAudioMixer */

typedef gboolean (*AudioMixerGetDoubleFunc) (WpAudioMixer *, WpAudioStream *,
    gdouble *);
typedef gint (*AudioMixerSetDoubleFunc) (WpAudioMixer *, WpAudioStream *,
    gdouble);
typedef gboolean (*AudioMixerGetBooleanFunc) (WpAudioMixer *, WpAudioStream *,
    gboolean *);
typedef gint (*AudioMixerSetBooleanFunc) (WpAudioMixer *, WpAudioStream *,
    gboolean);
typedef gboolean (*AudioMixerGetChannelFunc) (WpAudioMixer *, WpAudioStream *,
    guint, gdouble *);
typedef gint (*AudioMixerSetChannelFunc) (WpAudioMixer *, WpAudioStream *,
    guint, gdouble);

static int
audio_mixer_get_double (lua_State *L, AudioMixerGetDoubleFunc func)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  gdouble val = 0.0;

  if (mixer && func (mixer, stream, &val))
    lua_pushnumber (L, val);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_mixer_set_double (lua_State *L, AudioMixerSetDoubleFunc func)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  gdouble val = luaL_checknumber (L, 2);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));

  lua_pushinteger (L, mixer ? func (mixer, stream, val) : -ENOENT);
  return 1;
}

static int
audio_mixer_get_boolean (lua_State *L, AudioMixerGetBooleanFunc func)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  gboolean val = FALSE;

  if (mixer && func (mixer, stream, &val))
    lua_pushboolean (L, val);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_mixer_set_boolean (lua_State *L, AudioMixerSetBooleanFunc func)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  gboolean val;
  g_autoptr (WpAudioMixer) mixer = NULL;

  luaL_checktype (L, 2, LUA_TBOOLEAN);
  val = lua_toboolean (L, 2);
  mixer = WP_AUDIO_MIXER (wp_plugin_find (get_wp_core (L),
      "audio-mixer"));

  lua_pushinteger (L, mixer ? func (mixer, stream, val) : -ENOENT);
  return 1;
}

static int
audio_mixer_get_channel (lua_State *L, AudioMixerGetChannelFunc func)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  guint channel = luaL_checkinteger (L, 2);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  gdouble val = 0.0;

  if (mixer && func (mixer, stream, channel, &val))
    lua_pushnumber (L, val);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_mixer_set_channel (lua_State *L, AudioMixerSetChannelFunc func)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  guint channel = luaL_checkinteger (L, 2);
  gdouble val = luaL_checknumber (L, 3);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));

  lua_pushinteger (L, mixer ? func (mixer, stream, channel, val) : -ENOENT);
  return 1;
}

static int
audio_mixer_get_scale (lua_State *L)
{
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  if (mixer)
    wplua_enum_to_lua (L, wp_audio_mixer_get_scale (mixer),
        WP_TYPE_AUDIO_MIXER_SCALE);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_mixer_set_scale (lua_State *L)
{
  WpAudioMixerScale scale = wplua_lua_to_enum (L, 1,
      WP_TYPE_AUDIO_MIXER_SCALE);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  if (mixer)
    wp_audio_mixer_set_scale (mixer, scale);
  return 0;
}

static int
audio_mixer_get_volume (lua_State *L)
{
  return audio_mixer_get_double (L, wp_audio_mixer_get_volume);
}

static int
audio_mixer_set_volume (lua_State *L)
{
  return audio_mixer_set_double (L, wp_audio_mixer_set_volume);
}

static int
audio_mixer_get_mute (lua_State *L)
{
  return audio_mixer_get_boolean (L, wp_audio_mixer_get_mute);
}

static int
audio_mixer_set_mute (lua_State *L)
{
  return audio_mixer_set_boolean (L, wp_audio_mixer_set_mute);
}

static int
audio_mixer_get_monitor_volume (lua_State *L)
{
  return audio_mixer_get_double (L, wp_audio_mixer_get_monitor_volume);
}

static int
audio_mixer_set_monitor_volume (lua_State *L)
{
  return audio_mixer_set_double (L, wp_audio_mixer_set_monitor_volume);
}

static int
audio_mixer_get_monitor_mute (lua_State *L)
{
  return audio_mixer_get_boolean (L, wp_audio_mixer_get_monitor_mute);
}

static int
audio_mixer_set_monitor_mute (lua_State *L)
{
  return audio_mixer_set_boolean (L, wp_audio_mixer_set_monitor_mute);
}

static int
audio_mixer_get_n_channels (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  lua_pushinteger (L,
      mixer ? wp_audio_mixer_get_n_channels (mixer, stream) : 0);
  return 1;
}

static int
audio_mixer_get_channel_name (lua_State *L)
{
  WpAudioStream *stream = wplua_checkobject (L, 1, WP_TYPE_AUDIO_STREAM);
  guint channel = luaL_checkinteger (L, 2);
  g_autoptr (WpAudioMixer) mixer = WP_AUDIO_MIXER (
      wp_plugin_find (get_wp_core (L), "audio-mixer"));
  const gchar *name = NULL;

  if (mixer)
    name = wp_audio_mixer_get_channel_name (mixer, stream, channel);

  if (name)
    lua_pushstring (L, name);
  else
    lua_pushnil (L);
  return 1;
}

static int
audio_mixer_get_channel_volume (lua_State *L)
{
  return audio_mixer_get_channel (L, wp_audio_mixer_get_channel_volume);
}

static int
audio_mixer_set_channel_volume (lua_State *L)
{
  return audio_mixer_set_channel (L, wp_audio_mixer_set_channel_volume);
}

static int
audio_mixer_get_channel_monitor_volume (lua_State *L)
{
  return audio_mixer_get_channel (L,
      wp_audio_mixer_get_channel_monitor_volume);
}

static int
audio_mixer_set_channel_monitor_volume (lua_State *L)
{
  return audio_mixer_set_channel (L,
      wp_audio_mixer_set_channel_monitor_volume);
}

static const luaL_Reg audio_mixer_methods[] = {
  { "get_scale", audio_mixer_get_scale },
  { "set_scale", audio_mixer_set_scale },
  { "get_volume", audio_mixer_get_volume },
  { "set_volume", audio_mixer_set_volume },
  { "get_mute", audio_mixer_get_mute },
  { "set_mute", audio_mixer_set_mute },
  { "get_monitor_volume", audio_mixer_get_monitor_volume },
  { "set_monitor_volume", audio_mixer_set_monitor_volume },
  { "get_monitor_mute", audio_mixer_get_monitor_mute },
  { "set_monitor_mute", audio_mixer_set_monitor_mute },
  { "get_n_channels", audio_mixer_get_n_channels },
  { "get_channel_name", audio_mixer_get_channel_name },
  { "get_channel_volume", audio_mixer_get_channel_volume },
  { "set_channel_volume", audio_mixer_set_channel_volume },
  { "get_channel_monitor_volume", audio_mixer_get_channel_monitor_volume },
  { "set_channel_monitor_volume", audio_mixer_set_channel_monitor_volume },
  { NULL, NULL }
};

/* Client */

static gboolean
client_parse_permissions (const gchar * perms_str, guint32 *perms)
{
  *perms = 0;

  if (!perms_str)
    return FALSE;
  else if (g_strcmp0 (perms_str, "all") == 0)
    *perms = PW_PERM_ALL;
  else {
    for (guint i = 0; i < strlen (perms_str); i++) {
      switch (perms_str[i]) {
        case 'r': *perms |= PW_PERM_R; break;
        case 'w': *perms |= PW_PERM_W; break;
        case 'x': *perms |= PW_PERM_X; break;
        case 'm': *perms |= PW_PERM_M; break;
        case 'l': *perms |= PW_PERM_L; break;
        case '-': break;
        default:
          return FALSE;
      }
    }
  }
  return TRUE;
}

static int
client_update_permissions (lua_State *L)
{
  WpClient *client = wplua_checkobject (L, 1, WP_TYPE_CLIENT);
  g_autoptr (GArray) arr = NULL;

  luaL_checktype (L, 2, LUA_TTABLE);

  arr = g_array_new (FALSE, FALSE, sizeof (struct pw_permission));

  lua_pushnil(L);
  while (lua_next (L, -2)) {
    struct pw_permission perm = {0};

    if (lua_type (L, -2) == LUA_TSTRING &&
        (!g_ascii_strcasecmp (lua_tostring(L, -2), "any") ||
         !g_ascii_strcasecmp (lua_tostring(L, -2), "all")))
      perm.id = PW_ID_ANY;
    else if (lua_isinteger (L, -2))
      perm.id = lua_tointeger (L, -2);
    else
      luaL_error (L, "invalid key for permissions array");

    if (lua_type (L, -1) == LUA_TNUMBER) {
      if (!lua_isinteger (L, -1))
        luaL_error (L, "invalid permission number: %f", lua_tonumber (L, -1));
      perm.permissions = lua_tointeger (L, -1);
    } else if (lua_type (L, -1) != LUA_TSTRING ||
        !client_parse_permissions (lua_tostring (L, -1), &perm.permissions))
      luaL_error (L, "invalid permission string: '%s'",
          luaL_tolstring (L, -1, NULL));

    g_array_append_val (arr, perm);
    lua_pop (L, 1);
  }

  lua_pushinteger (L, wp_client_update_permissions_array (client, arr->len,
      (const struct pw_permission *) arr->data));
  return 1;
}

static int
client_update_properties (lua_State *L)
{
  WpClient *client = wplua_checkobject (L, 1, WP_TYPE_CLIENT);
  WpProperties *properties = NULL;

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else
    properties = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  lua_pushinteger (L, wp_client_update_properties (client, properties));
  return 1;
}

static int
client_send_error (lua_State *L)
{
  WpClient *client = wplua_checkobject (L, 1, WP_TYPE_CLIENT);
  guint id = luaL_checkinteger (L, 2);
  int res = luaL_checkinteger (L, 3);
  const char *message = luaL_checkstring (L, 4);
  lua_pushinteger (L, wp_client_send_error (client, id, res, message));
  return 1;
}

static int
client_attach_permission_manager (lua_State *L)
{
  WpClient *client = wplua_checkobject (L, 1, WP_TYPE_CLIENT);
  WpPermissionManager *pm =
      wplua_checkobject (L, 2, WP_TYPE_PERMISSION_MANAGER);

  wp_client_attach_permission_manager (client, pm);
  return 0;
}

static int
client_get_permission_manager (lua_State *L)
{
  WpClient *client = wplua_checkobject (L, 1, WP_TYPE_CLIENT);
  WpPermissionManager *pm = wp_client_get_permission_manager (client);
  if (pm)
    wplua_pushobject (L, pm);
  else
    lua_pushnil (L);
  return 1;
}

static const luaL_Reg client_methods[] = {
  { "update_permissions", client_update_permissions },
  { "update_properties", client_update_properties },
  { "send_error", client_send_error },
  { "attach_permission_manager", client_attach_permission_manager },
  { "get_permission_manager", client_get_permission_manager },
  { NULL, NULL }
};

/* WpPipewireObject */

static void
on_enum_params_done (WpPipewireObject * pwobj, GAsyncResult * res,
    GClosure * closure)
{
  g_autoptr (GError) error = NULL;
  GValue vals[2] = { G_VALUE_INIT, G_VALUE_INIT };
  int n_vals = 1;
  WpIterator *it;

  it = wp_pipewire_object_enum_params_finish (pwobj, res, &error);
  g_value_init (&vals[0], WP_TYPE_ITERATOR);
  g_value_set_boxed (&vals[0], it);
  if (!it) {
    g_value_init (&vals[1], G_TYPE_ERROR);
    g_value_set_boxed (&vals[1], error);
    n_vals = 2;
  }

  g_clear_pointer (&it, wp_iterator_unref);
  g_closure_invoke (closure, NULL, n_vals, vals, NULL);

  g_value_unset (&vals[0]);
  g_value_unset (&vals[1]);
  g_closure_invalidate (closure);
  g_closure_unref (closure);
}

static int
pipewire_object_enum_params (lua_State *L)
{
  WpPipewireObject *pwobj = wplua_checkobject (L, 1, WP_TYPE_PIPEWIRE_OBJECT);
  const gchar *id = luaL_checkstring (L, 2);
  GClosure * closure = wplua_checkclosure (L, 3);
  g_closure_sink (g_closure_ref (closure));
  lua_pushinteger (L, wp_pipewire_object_enum_params (pwobj, id, NULL, NULL,
      (GAsyncReadyCallback) on_enum_params_done, closure));
  return 1;
}

static int
pipewire_object_iterate_params (lua_State *L)
{
  WpPipewireObject *pwobj = wplua_checkobject (L, 1, WP_TYPE_PIPEWIRE_OBJECT);
  const gchar *id = luaL_checkstring (L, 2);
  WpSpaPod *filter = NULL;
  if (!lua_isnone (L, 3) && !lua_isnil (L, 3))
    filter = wplua_checkboxed (L, 3, WP_TYPE_SPA_POD);
  WpIterator *it = wp_pipewire_object_enum_params_sync (pwobj, id, filter);
  return push_wpiterator (L, it);
}

static int
pipewire_object_set_param (lua_State *L)
{
  WpPipewireObject *pwobj = wplua_checkobject (L, 1, WP_TYPE_PIPEWIRE_OBJECT);
  const gchar *id = luaL_checkstring (L, 2);
  WpSpaPod *pod = wplua_checkboxed (L, 3, WP_TYPE_SPA_POD);
  lua_pushinteger (L, wp_pipewire_object_set_param (pwobj, id, 0,
      wp_spa_pod_ref (pod)));
  return 1;
}

static int
pipewire_object_get_property (lua_State *L)
{
  WpPipewireObject *pwobj = wplua_checkobject (L, 1, WP_TYPE_PIPEWIRE_OBJECT);
  const char *key = luaL_checkstring (L, 2);
  const char *val = wp_pipewire_object_get_property (pwobj, key);
  lua_pushstring (L, val);
  return 1;
}

static const luaL_Reg pipewire_object_methods[] = {
  { "enum_params", pipewire_object_enum_params },
  { "iterate_params", pipewire_object_iterate_params },
  { "set_param" , pipewire_object_set_param },
  { "get_property", pipewire_object_get_property },
  { NULL, NULL }
};

/* WpState */

static int
state_new (lua_State *L)
{
  const gchar *name = luaL_checkstring (L, 1);
  WpState *state = wp_state_new (name);
  wplua_pushobject (L, state);
  return 1;
}

static int
state_clear (lua_State *L)
{
  WpState *state = wplua_checkobject (L, 1, WP_TYPE_STATE);
  wp_state_clear (state);
  return 0;
}

static int
state_save (lua_State *L)
{
  WpState *state = wplua_checkobject (L, 1, WP_TYPE_STATE);
  g_autoptr (WpProperties) props = NULL;
  g_autoptr (GError) error = NULL;

  if (lua_istable (L, 2))
    props = wplua_table_to_properties (L, 2);
  else
    props = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  gboolean saved = wp_state_save (state, props, &error);
  lua_pushboolean (L, saved);
  if (error)
    wplua_pushboxed (L, G_TYPE_ERROR, g_steal_pointer (&error));
  else
    lua_pushnil (L);
  return 2;
}

static int
state_save_after_timeout (lua_State *L)
{
  WpState *state = wplua_checkobject (L, 1, WP_TYPE_STATE);
  g_autoptr (WpProperties) props = NULL;

  if (lua_istable (L, 2))
    props = wplua_table_to_properties (L, 2);
  else
    props = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  wp_state_save_after_timeout (state, get_wp_core (L), props);
  return 0;
}

static int
state_load (lua_State *L)
{
  WpState *state = wplua_checkobject (L, 1, WP_TYPE_STATE);
  WpProperties *props = wp_state_load (state);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, props);
  return 1;
}

static const luaL_Reg state_methods[] = {
  { "clear", state_clear },
  { "save" , state_save },
  { "save_after_timeout", state_save_after_timeout },
  { "load" , state_load },
  { NULL, NULL }
};

/* WpStateMetadata */

static int
state_metadata_new (lua_State *L)
{
  const gchar *name = luaL_checkstring (L, 1);
  WpStateMetadata *state_meta = wp_state_metadata_new (get_wp_core (L), name);
  wplua_pushobject (L, state_meta);
  return 1;
}

static int
state_metadata_get_metadata (lua_State *L)
{
  WpStateMetadata *state_meta = wplua_checkobject (L, 1,
      WP_TYPE_STATE_METADATA);
  WpImplMetadata *metadata = wp_state_metadata_get_metadata (state_meta);
  if (metadata)
    wplua_pushobject (L, g_object_ref (metadata));
  else
    lua_pushnil (L);
  return 1;
}

static int
state_metadata_clear (lua_State *L)
{
  WpStateMetadata *state_meta = wplua_checkobject (L, 1,
      WP_TYPE_STATE_METADATA);
  wp_state_metadata_clear (state_meta);
  return 0;
}

static int
state_metadata_get (lua_State *L)
{
  WpStateMetadata *state_meta = wplua_checkobject (L, 1,
      WP_TYPE_STATE_METADATA);
  const gchar *key = luaL_checkstring (L, 2);
  const gchar *v = wp_state_metadata_get (state_meta, key);
  lua_pushstring (L, v);
  return 1;
}

static int
state_metadata_set (lua_State *L)
{
  WpStateMetadata *state_meta = wplua_checkobject (L, 1,
      WP_TYPE_STATE_METADATA);
  const gchar *key = luaL_checkstring (L, 2);
  const gchar *value = luaL_opt (L, luaL_checkstring, 3, NULL);
  wp_state_metadata_set (state_meta, key, value);
  return 0;
}

static const luaL_Reg state_metadata_methods[] = {
  { "get_metadata", state_metadata_get_metadata },
  { "clear", state_metadata_clear },
  { "get", state_metadata_get },
  { "set", state_metadata_set },
  { NULL, NULL }
};

/* ImplModule */

static int
impl_module_new (lua_State *L)
{
  const char *name, *args = NULL;
  g_autoptr (WpProperties) properties = NULL;

  name = luaL_checkstring (L, 1);

  if (lua_type (L, 2) != LUA_TNONE && lua_type (L, 2) != LUA_TNIL)
    args = luaL_checkstring (L, 2);

  if (lua_istable (L, 3))
    properties = wplua_table_to_properties (L, 3);
  else if (!lua_isnone (L, 3) && !lua_isnil (L, 3))
    properties = wp_properties_ref (wplua_checkboxed (L, 3,
        WP_TYPE_PROPERTIES));

  wplua_pushobject (L, wp_impl_module_new (get_wp_core (L),
      name, args, properties));
  return 1;
}

/* WpConf */


static int
conf_new (lua_State *L)
{
  const char *path = luaL_checkstring (L, 1);
  WpProperties *p = NULL;
  WpConf *conf = NULL;

  if (lua_istable (L, 2))
    p = wplua_table_to_properties (L, 2);
  else if (!lua_isnone (L, 2) && !lua_isnil (L, 2))
    p = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  conf = wp_conf_new (path, p);
  if (conf) {
    wplua_pushobject (L, conf);
  } else
    lua_pushnil (L);
  return 1;
}

static int
conf_open (lua_State *L)
{
  WpConf *conf = wplua_checkobject (L, 1, WP_TYPE_CONF);
  g_autoptr (GError) err = NULL;

  if (wp_conf_open (conf, &err)) {
    lua_pushnil (L);
  } else
    wplua_pushboxed (L, G_TYPE_ERROR, g_steal_pointer (&err));
  return 1;
}

static int
conf_close (lua_State *L)
{
  WpConf *conf = wplua_checkobject (L, 1, WP_TYPE_CONF);

  wp_conf_close (conf);
  return 0;
}

static int
conf_get_section_as_properties (lua_State *L)
{
  const char *section = NULL;
  g_autoptr (WpConf) conf = NULL;
  g_autoptr (WpSpaJson) s = NULL;
  WpProperties *props = NULL;
  int argi = 1;

  /* check if called as method on object */
  if (lua_isuserdata (L, argi)) {
    conf = g_object_ref (wplua_checkobject (L, argi, WP_TYPE_CONF));
    argi++;
  } else {
    conf = wp_core_get_conf (get_wp_core (L));
  }

  section = luaL_checkstring (L, argi);
  argi++;

  if (lua_istable (L, argi))
    props = wplua_table_to_properties (L, argi);
  else if (!lua_isnone (L, argi) && !lua_isnil (L, argi))
    props = wp_properties_ref (wplua_checkboxed (L, argi, WP_TYPE_PROPERTIES));
  else
    props = wp_properties_new_empty ();

  if (conf) {
    s = wp_conf_get_section (conf, section);
    if (s && wp_spa_json_is_object (s))
      wp_properties_update_from_json (props, s);
  }
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, props);
  return 1;
}

static int
conf_get_section_as_object (lua_State *L)
{
  const char *section = NULL;
  g_autoptr (WpConf) conf = NULL;
  g_autoptr (WpSpaJson) s = NULL;
  int argi = 1;

  /* check if called as method on object */
  if (lua_isuserdata (L, argi)) {
    conf = g_object_ref (wplua_checkobject (L, argi, WP_TYPE_CONF));
    argi++;
  } else {
    conf = wp_core_get_conf (get_wp_core (L));
  }

  section = luaL_checkstring (L, argi);
  argi++;

  if (conf) {
    s = wp_conf_get_section (conf, section);
    if (s && wp_spa_json_is_object (s)) {
      push_luajson (L, s, INT_MAX);
      return 1;
    }
  }

  if (lua_istable (L, argi))
    lua_pushvalue (L, argi);
  else
    lua_newtable (L);
  return 1;
}

static int
conf_get_section_as_array (lua_State *L)
{
  const char *section = NULL;
  g_autoptr (WpConf) conf = NULL;
  g_autoptr (WpSpaJson) s = NULL;
  int argi = 1;

  /* check if called as method on object */
  if (lua_isuserdata (L, argi)) {
    conf = g_object_ref (wplua_checkobject (L, argi, WP_TYPE_CONF));
    argi++;
  } else {
    conf = wp_core_get_conf (get_wp_core (L));
  }

  section = luaL_checkstring (L, argi);
  argi++;

  if (conf) {
    s = wp_conf_get_section (conf, section);
    if (s && wp_spa_json_is_array (s)) {
      push_luajson (L, s, INT_MAX);
      return 1;
    }
  }

  if (lua_istable (L, argi))
    lua_pushvalue (L, argi);
  else
    lua_newtable (L);
  return 1;
}

static int
conf_get_section_as_json (lua_State *L)
{
  const char *section = NULL;
  g_autoptr (WpConf) conf = NULL;
  g_autoptr (WpSpaJson) s = NULL;
  WpSpaJson *fb = NULL;
  int argi = 1;

  /* check if called as method on object */
  if (lua_isuserdata (L, argi)) {
    conf = g_object_ref (wplua_checkobject (L, argi, WP_TYPE_CONF));
    argi++;
  } else {
    conf = wp_core_get_conf (get_wp_core (L));
  }

  section = luaL_checkstring (L, argi);
  argi++;

  if (lua_isuserdata (L, argi))
    fb = wplua_checkboxed (L, argi, WP_TYPE_SPA_JSON);

  if (conf) {
    s = wp_conf_get_section (conf, section);
    if (!s && fb)
      s = wp_spa_json_ref (fb);
    if (s) {
      wplua_pushboxed (L, WP_TYPE_SPA_JSON,
          wp_spa_json_ensure_unique_owner (g_steal_pointer (&s)));
      return 1;
    }
  }

  lua_pushnil (L);
  return 1;
}

static const luaL_Reg conf_methods[] = {
  { "open", conf_open },
  { "close", conf_close },
  { "get_section_as_properties", conf_get_section_as_properties },
  { "get_section_as_object", conf_get_section_as_object },
  { "get_section_as_array", conf_get_section_as_array },
  { "get_section_as_json", conf_get_section_as_json },
  { NULL, NULL }
};

/* JsonUtils */

static gboolean
json_utils_match_rules_cb (gpointer data, const gchar * action,
    WpSpaJson * value, GError ** error)
{
  lua_State *L = data;
  g_autoptr (GError) pcall_err = NULL;
  gboolean ret = TRUE;
  int top = lua_gettop (L);

  /* this callback is called within the context of json_utils_match_rules()
   * and the Lua callback function is at the top of the stack at this point */

  /* re-push the function because lua_call pops it; then, push arguments */
  lua_pushvalue (L, -1);
  lua_pushstring (L, action);
  wplua_pushboxed (L, WP_TYPE_SPA_JSON, wp_spa_json_ref (value));

  lua_call (L, 2, 2);

  ret = lua_toboolean (L, -2);
  if (!ret) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "%s", lua_tostring (L, -1));
  }

  lua_settop (L, top);
  return ret;
}

static int
json_utils_match_rules (lua_State *L)
{
  g_autoptr (WpProperties) properties = NULL;
  g_autoptr (GError) error = NULL;
  WpSpaJson *json;
  gboolean res;

  json = wplua_checkboxed (L, 1, WP_TYPE_SPA_JSON);
  luaL_checktype (L, 3, LUA_TFUNCTION);

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else
    properties = wp_properties_ref (wplua_checkboxed (L, 2, WP_TYPE_PROPERTIES));

  res = wp_json_utils_match_rules (json, properties, json_utils_match_rules_cb,
      L, &error);

  lua_pushboolean (L, res);
  if (error)
    wplua_pushboxed (L, G_TYPE_ERROR, g_error_copy (error));
  else
    lua_pushnil (L);
  return 2;
}

static int
json_utils_match_rules_update_properties (lua_State *L)
{
  WpProperties *properties = NULL;
  WpSpaJson *json;
  int count;

  json = wplua_checkboxed (L, 1, WP_TYPE_SPA_JSON);

  if (lua_istable (L, 2))
    properties = wplua_table_to_properties (L, 2);
  else
    properties = wp_properties_ref (wplua_checkboxed (L, 2,
        WP_TYPE_PROPERTIES));

  count = wp_json_utils_match_rules_update_properties (json, properties);

  wplua_pushboxed (L, WP_TYPE_PROPERTIES, properties);
  lua_pushinteger (L, count);
  return 2;
}

static const luaL_Reg json_utils_funcs[] = {
  { "match_rules", json_utils_match_rules },
  { "match_rules_update_properties", json_utils_match_rules_update_properties },
  { NULL, NULL }
};

/* Rules */

static int
rules_new (lua_State *L)
{
  wplua_pushobject (L, wp_rules_new (get_wp_core (L)));
  return 1;
}

static int
rules_add_rule (lua_State *L)
{
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);
  WpObjectInterest *matches = wplua_checkboxed (L, 2, WP_TYPE_OBJECT_INTEREST);
  WpSpaJson *actions = wplua_checkboxed (L, 3, WP_TYPE_SPA_JSON);

  lua_pushinteger (L, wp_rules_add_rule (rules, matches, actions));
  return 1;
}

static int
rules_add_json_rule (lua_State *L)
{
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);
  WpSpaJson *json_rule = wplua_checkboxed (L, 2, WP_TYPE_SPA_JSON);

  lua_pushinteger (L, wp_rules_add_json_rule (rules, json_rule));
  return 1;
}

static int
rules_remove_rule (lua_State *L)
{
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);
  guint32 rule_id = luaL_checkinteger (L, 2);

  wp_rules_remove_rule (rules, rule_id);
  return 0;
}

static WpProperties *
rules_check_properties (lua_State *L, int idx)
{
  if (lua_istable (L, idx))
    return wplua_table_to_properties (L, idx);
  return wp_properties_ref (wplua_checkboxed (L, idx, WP_TYPE_PROPERTIES));
}

static int
rules_push_match_result (lua_State *L, gboolean res, GError * error)
{
  lua_pushboolean (L, res);
  if (error)
    wplua_pushboxed (L, G_TYPE_ERROR, g_error_copy (error));
  else
    lua_pushnil (L);
  return 2;
}

static int
rules_match_properties (lua_State *L)
{
  g_autoptr (WpProperties) properties = NULL;
  g_autoptr (GError) error = NULL;
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);
  gboolean res;

  luaL_checktype (L, 3, LUA_TFUNCTION);
  lua_settop (L, 3);
  properties = rules_check_properties (L, 2);

  res = wp_rules_match_properties (rules, properties,
      json_utils_match_rules_cb, L, &error);
  return rules_push_match_result (L, res, error);
}

static int
rules_match_object (lua_State *L)
{
  g_autoptr (WpProperties) properties = NULL;
  g_autoptr (GError) error = NULL;
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);
  GObject *object = wplua_checkobject (L, 2, G_TYPE_OBJECT);
  gboolean res;

  /* the extra properties are optional */
  if (lua_isfunction (L, 3)) {
    lua_settop (L, 3);
  } else {
    luaL_checktype (L, 4, LUA_TFUNCTION);
    lua_settop (L, 4);
    properties = rules_check_properties (L, 3);
  }

  res = wp_rules_match_object (rules, object, properties,
      json_utils_match_rules_cb, L, &error);
  return rules_push_match_result (L, res, error);
}

static int
rules_get_updated_properties (lua_State *L)
{
  g_autoptr (WpProperties) properties = NULL;
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);

  properties = rules_check_properties (L, 2);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES,
      wp_rules_get_updated_properties (rules, properties));
  return 1;
}

static int
rules_get_updated_object_properties (lua_State *L)
{
  g_autoptr (WpProperties) properties = NULL;
  WpRules *rules = wplua_checkobject (L, 1, WP_TYPE_RULES);
  GObject *object = wplua_checkobject (L, 2, G_TYPE_OBJECT);

  if (!lua_isnoneornil (L, 3))
    properties = rules_check_properties (L, 3);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES,
      wp_rules_get_updated_object_properties (rules, object, properties));
  return 1;
}

static const luaL_Reg rules_funcs[] = {
  { "add_rule", rules_add_rule },
  { "add_json_rule", rules_add_json_rule },
  { "remove_rule", rules_remove_rule },
  { "match_properties", rules_match_properties },
  { "match_object", rules_match_object },
  { "get_updated_properties", rules_get_updated_properties },
  { "get_updated_object_properties", rules_get_updated_object_properties },
  { NULL, NULL }
};

/* ProcInfo */

static int
proc_info_get_pid (lua_State *L)
{
  WpProcInfo *pi = wplua_checkboxed (L, 1, WP_TYPE_PROC_INFO);
  lua_pushinteger (L, wp_proc_info_get_pid (pi));
  return 1;
}

static int
proc_info_get_parent_pid (lua_State *L)
{
  WpProcInfo *pi = wplua_checkboxed (L, 1, WP_TYPE_PROC_INFO);
  lua_pushinteger (L, wp_proc_info_get_parent_pid (pi));
  return 1;
}

static int
proc_info_get_n_args (lua_State *L)
{
  WpProcInfo *pi = wplua_checkboxed (L, 1, WP_TYPE_PROC_INFO);
  lua_pushinteger (L, wp_proc_info_get_n_args (pi));
  return 1;
}

static int
proc_info_get_arg (lua_State *L)
{
  WpProcInfo *pi = wplua_checkboxed (L, 1, WP_TYPE_PROC_INFO);
  guint index = luaL_checkinteger (L, 2);
  lua_pushstring (L, wp_proc_info_get_arg (pi, index));
  return 1;
}

static int
proc_info_get_cgroup (lua_State *L)
{
  WpProcInfo *pi = wplua_checkboxed (L, 1, WP_TYPE_PROC_INFO);
  lua_pushstring (L, wp_proc_info_get_cgroup (pi));
  return 1;
}

static const luaL_Reg proc_info_funcs[] = {
  { "get_pid", proc_info_get_pid },
  { "get_parent_pid", proc_info_get_parent_pid },
  { "get_cgroup", proc_info_get_cgroup },
  { "get_n_args", proc_info_get_n_args },
  { "get_arg", proc_info_get_arg },
  { NULL, NULL }
};

/* ProcUtils */

static int
proc_utils_get_proc_info (lua_State *L)
{
  guint pid = luaL_checkinteger (L, 1);
  WpProcInfo *pi = wp_proc_utils_get_proc_info (pid);
  if (pi)
    wplua_pushboxed (L, WP_TYPE_PROC_INFO, pi);
  else
    lua_pushnil (L);
  return 1;
}

static const luaL_Reg proc_utils_funcs[] = {
  { "get_proc_info", proc_utils_get_proc_info },
  { NULL, NULL }
};

/* Properties */

static int
properties_new (lua_State *L)
{
  WpProperties *props;

  if (lua_istable (L, 1))
    props = wplua_table_to_properties (L, 1);
  else if (!lua_isnone (L, 1) && !lua_isnil (L, 1))
    props = wp_properties_ref (wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES));
  else
    props = wp_properties_new_empty ();

  wplua_pushboxed (L, WP_TYPE_PROPERTIES, props);
  return 1;
}

static int
properties_get_boolean (lua_State *L)
{
  WpProperties *props = wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES);
  const char *key = luaL_checkstring (L, 2);
  const char *val = wp_properties_get (props, key);
  if (val)
    lua_pushboolean (L, spa_atob (val));
  else
    lua_pushnil (L);
  return 1;
}

static int
properties_get_int (lua_State *L)
{
  WpProperties *props = wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES);
  const char *key = luaL_checkstring (L, 2);
  const char *val = wp_properties_get (props, key);
  if (val) {
    gint64 int_val = 0;
    if (spa_atoi64 (val, &int_val, 10))
      lua_pushinteger (L, int_val);
    else
      lua_pushnil (L);
  } else {
    lua_pushnil (L);
  }
  return 1;
}

static int
properties_get_float (lua_State *L)
{
  WpProperties *props = wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES);
  const char *key = luaL_checkstring (L, 2);
  const char *val = wp_properties_get (props, key);
  if (val) {
    double d_val = 0;
    if (spa_atod (val, &d_val))
      lua_pushnumber (L, d_val);
    else
      lua_pushnil (L);
  } else {
    lua_pushnil (L);
  }
  return 1;
}

static int
properties_get_count (lua_State *L)
{
  WpProperties *props = wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES);
  lua_pushinteger (L, wp_properties_get_count (props));
  return 1;
}

static int
properties_copy (lua_State *L)
{
  WpProperties *props = wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES);
  WpProperties *copy = wp_properties_copy (props);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, copy);
  return 1;
}

static int
properties_parse (lua_State *L)
{
  WpProperties *props = wplua_checkboxed (L, 1, WP_TYPE_PROPERTIES);
  wplua_properties_to_table (L, props);
  return 1;
}

static const luaL_Reg properties_funcs[] = {
  { "get_boolean", properties_get_boolean },
  { "get_int", properties_get_int },
  { "get_float", properties_get_float },
  { "get_count", properties_get_count },
  { "copy", properties_copy },
  { "parse", properties_parse },
  { NULL, NULL }
};

/* WpSettings */

static int
settings_get (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  if (s) {
    WpSpaJson *j = wp_settings_get (s, setting);
    if (j)
      wplua_pushboxed (L, WP_TYPE_SPA_JSON, j);
    else
      lua_pushnil (L);
  } else
    lua_pushnil (L);
  return 1;
}

static int
settings_get_boolean (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  gboolean val = FALSE;

  if (s) {
    g_autoptr (WpSpaJson) j = wp_settings_get (s, setting);
    if (j)
      wp_spa_json_parse_boolean (j, &val);
  }

  lua_pushboolean (L, val);
  return 1;
}

static int
settings_get_int (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  gint val = 0;

  if (s) {
    g_autoptr (WpSpaJson) j = wp_settings_get (s, setting);
    if (j)
      wp_spa_json_parse_int (j, &val);
  }

  lua_pushinteger (L, val);
  return 1;
}

static int
settings_get_float (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  float val = 0.0;

  if (s) {
    g_autoptr (WpSpaJson) j = wp_settings_get (s, setting);
    if (j)
      wp_spa_json_parse_float (j, &val);
  }

  lua_pushnumber (L, val);
  return 1;
}

static int
settings_get_string (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));

  if (s) {
    g_autoptr (WpSpaJson) j = wp_settings_get (s, setting);
    if (j) {
      g_autofree gchar *val = wp_spa_json_parse_string (j);
      if (val) {
        lua_pushstring (L, val);
        return 1;
      }
    }
  }

  lua_pushstring (L, "");
  return 1;
}

static int
settings_get_array (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  g_autoptr (WpSpaJson) val = NULL;

  if (s) {
    g_autoptr (WpSpaJson) j = wp_settings_get (s, setting);
    if (j && wp_spa_json_is_array (j)) {
      push_luajson (L, j, INT_MAX);
      return 1;
    }
  }

  val = wp_spa_json_new_array (NULL, NULL);
  push_luajson (L, val, INT_MAX);
  return 1;
}

static int
settings_get_object (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  g_autoptr (WpSpaJson) val = NULL;

  if (s) {
    g_autoptr (WpSpaJson) j = wp_settings_get (s, setting);
    if (j && wp_spa_json_is_object (j)) {
      push_luajson (L, j, INT_MAX);
      return 1;
    }
  }

  val = wp_spa_json_new_object (NULL, NULL, NULL);
  push_luajson (L, val, INT_MAX);
  return 1;
}

static int
settings_get_saved (lua_State *L)
{
  const char *setting = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  if (s) {
    WpSpaJson *j = wp_settings_get_saved (s, setting);
    if (j)
      wplua_pushboxed (L, WP_TYPE_SPA_JSON, j);
    else
      lua_pushnil (L);
  } else
    lua_pushnil (L);
  return 1;
}

static void
settings_change_done (WpSettings *s, GAsyncResult * res, GClosure * closure)
{
  g_autoptr (GError) error = NULL;
  GValue val = G_VALUE_INIT;
  int n_vals = 0;

  if (!wp_settings_change_finish (s, res, &error)) {
    if (!closure) {
      wp_warning_object (s, "%s", error->message);
      return;
    }
    wp_debug_object (s, "%s", error->message);
    g_value_init (&val, G_TYPE_ERROR);
    g_value_set_boxed (&val, error);
    n_vals = 1;
  }
  if (!closure)
    return;
  g_closure_invoke (closure, NULL, n_vals, &val, NULL);
  g_value_unset (&val);
  g_closure_invalidate (closure);
  g_closure_unref (closure);
}

/* the optional callback is called once the change is stored, or with an error
   if it failed */
static GAsyncReadyCallback
settings_check_callback (lua_State *L, int idx, GClosure ** closure)
{
  *closure = luaL_opt (L, wplua_checkclosure, idx, NULL);
  if (*closure)
    g_closure_sink (g_closure_ref (*closure));
  return (GAsyncReadyCallback) settings_change_done;
}

static void
settings_check_plugin (lua_State *L, WpSettings * s, GClosure * closure)
{
  if (s)
    return;
  if (closure) {
    g_closure_invalidate (closure);
    g_closure_unref (closure);
  }
  luaL_error (L, "The settings plugin is not loaded");
}

static int
settings_set (lua_State *L)
{
  const char *key = luaL_checkstring (L, 1);
  WpSpaJson *val = wplua_checkboxed (L, 2, WP_TYPE_SPA_JSON);
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 3, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  settings_check_plugin (L, s, closure);
  wp_settings_set (s, key, val, NULL, cb, closure);
  return 0;
}

static int
settings_reset (lua_State *L)
{
  const char *key = luaL_checkstring (L, 1);
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 2, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  settings_check_plugin (L, s, closure);
  wp_settings_reset (s, key, NULL, cb, closure);
  return 0;
}

static int
settings_save (lua_State *L)
{
  const char *key = luaL_checkstring (L, 1);
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 2, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  settings_check_plugin (L, s, closure);
  wp_settings_save (s, key, NULL, cb, closure);
  return 0;
}

static int
settings_delete (lua_State *L)
{
  const char *key = luaL_checkstring (L, 1);
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 2, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  settings_check_plugin (L, s, closure);
  wp_settings_delete (s, key, NULL, cb, closure);
  return 0;
}

static int
settings_reset_all (lua_State *L)
{
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 1, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  if (s)
    wp_settings_reset_all (s, NULL, cb, closure);
  else if (closure) {
    g_closure_invalidate (closure);
    g_closure_unref (closure);
  }
  return 0;
}

static int
settings_save_all (lua_State *L)
{
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 1, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  if (s)
    wp_settings_save_all (s, NULL, cb, closure);
  else if (closure) {
    g_closure_invalidate (closure);
    g_closure_unref (closure);
  }
  return 0;
}

static int
settings_delete_all (lua_State *L)
{
  GClosure *closure = NULL;
  GAsyncReadyCallback cb = settings_check_callback (L, 1, &closure);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  if (s)
    wp_settings_delete_all (s, NULL, cb, closure);
  else if (closure) {
    g_closure_invalidate (closure);
    g_closure_unref (closure);
  }
  return 0;
}

static int
settings_iterate (lua_State *L)
{
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));
  WpIterator *it = wp_settings_new_iterator (s);
  return push_settings_wpiterator (L, it);
}

static int
settings_subscribe (lua_State *L)
{
  const gchar *pattern = luaL_checkstring (L, 1);
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));

  guintptr sub_id = 0;

  GClosure * closure = wplua_function_to_closure (L, -1);

  if (s)
    sub_id = wp_settings_subscribe_closure (s, pattern, closure);

  lua_pushinteger (L, sub_id);
  return 1;
}

static int
settings_unsubscribe (lua_State *L)
{
  guintptr sub_id = luaL_checkinteger (L, 1);
  gboolean ret = FALSE;
  g_autoptr (WpSettings) s = WP_SETTINGS (
      wp_plugin_find (get_wp_core (L), "settings-instance"));

  if (s)
    ret = wp_settings_unsubscribe (s, sub_id);

  lua_pushboolean (L, ret);
  return 1;
}

static const luaL_Reg settings_methods[] = {
  { "get", settings_get },
  { "get_boolean", settings_get_boolean },
  { "get_int", settings_get_int },
  { "get_float", settings_get_float },
  { "get_string", settings_get_string },
  { "get_array", settings_get_array },
  { "get_object", settings_get_object },
  { "get_saved", settings_get_saved },
  { "set", settings_set },
  { "reset", settings_reset },
  { "save", settings_save },
  { "delete", settings_delete },
  { "reset_all", settings_reset_all },
  { "save_all", settings_save_all },
  { "delete_all", settings_delete_all },
  { "iterate", settings_iterate },
  { "subscribe", settings_subscribe },
  { "unsubscribe", settings_unsubscribe },
  { NULL, NULL }
};

/* WpEvent */

static int
event_get_properties (lua_State *L)
{
  WpEvent *event = wplua_checkboxed (L, 1, WP_TYPE_EVENT);
  WpProperties *props = wp_event_get_properties (event);
  wplua_pushboxed (L, WP_TYPE_PROPERTIES, props);
  return 1;
}

static int
event_get_source (lua_State *L)
{
  WpEvent *event = wplua_checkboxed (L, 1, WP_TYPE_EVENT);
  wplua_pushobject (L, wp_event_get_source (event));
  return 1;
}

static int
event_get_subject (lua_State *L)
{
  WpEvent *event = wplua_checkboxed (L, 1, WP_TYPE_EVENT);
  wplua_pushobject (L, wp_event_get_subject (event));
  return 1;
}

static int
event_stop_processing (lua_State *L)
{
  WpEvent *event = wplua_checkboxed (L, 1, WP_TYPE_EVENT);
  wp_event_stop_processing (event);
  return 0;
}

static int
event_set_data (lua_State *L)
{
  WpEvent *event = wplua_checkboxed (L, 1, WP_TYPE_EVENT);
  const gchar *key = luaL_checkstring (L, 2);
  GType type = G_TYPE_INVALID;
  g_auto (GValue) value = G_VALUE_INIT;
  const GValue *data = NULL;

  switch (lua_type (L, 3)) {
  case LUA_TNONE:
  case LUA_TNIL:
    break;
  case LUA_TUSERDATA:
    type = wplua_gvalue_userdata_type (L, 3);
    if (G_UNLIKELY (type == G_TYPE_INVALID))
      wp_warning ("cannot set userdata on event data (not GValue userdata)");
    break;
  case LUA_TBOOLEAN:
    type = G_TYPE_BOOLEAN;
    break;
  case LUA_TNUMBER:
    type = lua_isinteger (L, 3) ? G_TYPE_INT64 : G_TYPE_DOUBLE;
    break;
  case LUA_TSTRING:
    type = G_TYPE_STRING;
    break;
  case LUA_TTABLE:
    type = WP_TYPE_PROPERTIES;
    break;
  default:
    wp_warning ("cannot set value on event data (value type not supported)");
    break;
  }

  if (type != G_TYPE_INVALID) {
    g_value_init (&value, type);
    wplua_lua_to_gvalue (L, 3, &value);
    data = &value;
  }

  wp_event_set_data (event, key, data);
  return 0;
}

static int
event_get_data (lua_State *L)
{
  WpEvent *event = wplua_checkboxed (L, 1, WP_TYPE_EVENT);
  const gchar *key = luaL_checkstring (L, 2);
  const GValue *data = wp_event_get_data (event, key);
  if (data)
    wplua_gvalue_to_lua (L, data);
  else
    lua_pushnil (L);
  return 1;
}

static const luaL_Reg event_methods[] = {
  { "get_properties", event_get_properties },
  { "get_source", event_get_source },
  { "get_subject", event_get_subject },
  { "stop_processing", event_stop_processing },
  { "set_data", event_set_data },
  { "get_data", event_get_data },
  { NULL, NULL }
};

/* WpEventDispatcher */

static int
event_dispatcher_push_event (lua_State *L)
{
  const gchar *type = NULL;
  gint priority = 0;
  WpProperties *properties = NULL;
  GObject *source = NULL;
  GObject *subject = NULL;
  WpEvent *event = NULL;

  if (lua_type (L, 1) == LUA_TTABLE) {
    lua_pushliteral (L, "type");
    if (lua_gettable (L, 1) != LUA_TSTRING)
      luaL_error (L, "EventDispatcher.push_event: expected 'type' as string");
    type = lua_tostring (L, -1);
    // not popping to keep the string allocated

    lua_pushliteral (L, "priority");
    if (lua_gettable (L, 1) != LUA_TNUMBER)
      luaL_error (L, "EventDispatcher.push_event: expected 'priority' as number");
    priority = lua_tointeger (L, -1);
    lua_pop (L, 1);

    lua_pushliteral (L, "properties");
    if (lua_istable (L, -1))
      properties = wplua_table_to_properties (L, -1);
    else if (!lua_isnil (L, -1) && !lua_isnone (L, -1) && !lua_isstring (L, -1))
      properties = wp_properties_ref (
          wplua_checkboxed (L, -1, WP_TYPE_PROPERTIES));
    lua_pop (L, 1);

    lua_pushliteral (L, "source");
    if (lua_gettable (L, 1) != LUA_TNIL)
      source = wplua_checkobject (L, -1, G_TYPE_OBJECT);
    lua_pop (L, 1);

    lua_pushliteral (L, "subject");
    if (lua_gettable (L, 1) != LUA_TNIL)
      subject = wplua_checkobject (L, -1, G_TYPE_OBJECT);
    lua_pop (L, 1);

    event = wp_event_new (type, priority, properties, source, subject);
  } else {
    event = wp_event_ref (wplua_checkboxed (L, 1, WP_TYPE_EVENT));
  }

  g_autoptr (WpEventDispatcher) dispatcher =
      wp_event_dispatcher_get_instance (get_wp_core (L));
  wp_event_dispatcher_push_event (dispatcher, wp_event_ref (event));
  wplua_pushboxed (L, WP_TYPE_EVENT, event);
  return 1;
}

static const luaL_Reg event_dispatcher_funcs[] = {
  { "push_event", event_dispatcher_push_event },
  { NULL, NULL }
};

/* WpPermissionManager */

static int
permission_manager_new (lua_State *L)
{
  WpPermissionManager *pm = wp_permission_manager_new (get_wp_core (L));
  wplua_pushobject (L, pm);
  return 1;
}

static int
permission_manager_set_default_permissions (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);
  guint32 perms = PW_PERM_ALL;

  if (lua_isinteger (L, 2)) {
    perms = luaL_checkinteger (L, 2);
  } else if (lua_isstring (L, 2)) {
    const gchar *perms_str = luaL_checkstring (L, 2);
    if (!client_parse_permissions (perms_str, &perms))
      luaL_error (L, "invalid permission string: '%s'", perms_str);
  } else {
    luaL_error (L, "invalid permission argument");
  }

  wp_permission_manager_set_default_permissions (pm, perms);
  return 0;
}

static int
permission_manager_get_default_permissions (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);
  guint32 perms = wp_permission_manager_get_default_permissions (pm);
  lua_pushinteger (L, perms);
  return 1;
}

static int
permission_manager_set_core_permissions (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);
  guint32 perms = PW_PERM_ALL;

  if (lua_isinteger (L, 2)) {
    perms = luaL_checkinteger (L, 2);
  } else if (lua_isstring (L, 2)) {
    const gchar *perms_str = luaL_checkstring (L, 2);
    if (!client_parse_permissions (perms_str, &perms))
      luaL_error (L, "invalid permission string: '%s'", perms_str);
  } else {
    luaL_error (L, "invalid permission argument");
  }

  wp_permission_manager_set_core_permissions (pm, perms);
  return 0;
}

static int
permission_manager_add_interest_match (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);
  GClosure * closure = wplua_function_to_closure (L, 2);
  WpObjectInterest *interest = wplua_checkboxed (L, 3, WP_TYPE_OBJECT_INTEREST);
  guint32 id;

  id = wp_permission_manager_add_interest_match_closure (pm, closure,
      wp_object_interest_ref (interest));
  lua_pushinteger (L, id);
  return 1;
}

static int
permission_manager_add_interest_match_simple (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);
  guint32 perms = luaL_checkinteger (L, 2);
  WpObjectInterest *interest = wplua_checkboxed (L, 3, WP_TYPE_OBJECT_INTEREST);
  guint32 id;

  id = wp_permission_manager_add_interest_match_simple (pm, perms,
      wp_object_interest_ref (interest));
  lua_pushinteger (L, id);
  return 1;
}

static int
permission_manager_add_rules_match (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1, WP_TYPE_PERMISSION_MANAGER);
  WpSpaJson *rules = wplua_checkboxed (L, 2, WP_TYPE_SPA_JSON);
  guint32 id;

  id = wp_permission_manager_add_rules_match (pm, wp_spa_json_ref (rules));
  lua_pushinteger (L, id);
  return 1;
}

static int
permission_manager_remove_match (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);
  guint interest_id = luaL_checkinteger (L, 2);

  wp_permission_manager_remove_match (pm, interest_id);
  return 0;
}

static int
permission_manager_update_permissions (lua_State *L)
{
  WpPermissionManager *pm = wplua_checkobject (L, 1,
      WP_TYPE_PERMISSION_MANAGER);

  wp_permission_manager_update_permissions (pm);
  return 0;
}

static const luaL_Reg permission_manager_funcs[] = {
  { "set_default_permissions", permission_manager_set_default_permissions },
  { "get_default_permissions", permission_manager_get_default_permissions },
  { "set_core_permissions", permission_manager_set_core_permissions },
  { "add_interest_match", permission_manager_add_interest_match },
  { "add_interest_match_simple", permission_manager_add_interest_match_simple },
  { "add_rules_match", permission_manager_add_rules_match },
  { "remove_match", permission_manager_remove_match },
  { "update_permissions", permission_manager_update_permissions },
  { NULL, NULL }
};

/* WpDynamicRules */

static int
dynamic_rules_new (lua_State *L)
{
  WpDynamicRules *dr = wp_dynamic_rules_new (get_wp_core (L));
  wplua_pushobject (L, dr);
  return 1;
}

static int
dynamic_rules_add_condition_rule (lua_State *L)
{
  WpDynamicRules *dr = wplua_checkobject (L, 1, WP_TYPE_DYNAMIC_RULES);
  WpObjectInterest *matches = wplua_checkboxed (L, 2, WP_TYPE_OBJECT_INTEREST);
  WpSpaJson *actions = wplua_checkboxed (L, 3, WP_TYPE_SPA_JSON);
  GClosure *closure = wplua_function_to_closure (L, 4);
  guint32 id;

  id = wp_dynamic_rules_add_condition_rule_closure (dr,
      wp_object_interest_ref (matches), wp_spa_json_ref (actions), closure);
  lua_pushinteger (L, id);
  return 1;
}

static int
dynamic_rules_add_json_rule (lua_State *L)
{
  WpDynamicRules *dr = wplua_checkobject (L, 1, WP_TYPE_DYNAMIC_RULES);
  WpSpaJson *json_rule = wplua_checkboxed (L, 2, WP_TYPE_SPA_JSON);
  guint32 id;

  id = wp_dynamic_rules_add_json_rule (dr, wp_spa_json_ref (json_rule));
  lua_pushinteger (L, id);
  return 1;
}

static int
dynamic_rules_remove_rule (lua_State *L)
{
  WpDynamicRules *dr = wplua_checkobject (L, 1, WP_TYPE_DYNAMIC_RULES);
  guint32 rule_id = luaL_checkinteger (L, 2);

  wp_dynamic_rules_remove_rule (dr, rule_id);
  return 0;
}

static int
dynamic_rules_add_object (lua_State *L)
{
  WpDynamicRules *dr = wplua_checkobject (L, 1, WP_TYPE_DYNAMIC_RULES);
  WpObject *object = wplua_checkobject (L, 2, WP_TYPE_OBJECT);

  wp_dynamic_rules_add_object (dr, object);
  return 0;
}

static int
dynamic_rules_remove_object (lua_State *L)
{
  WpDynamicRules *dr = wplua_checkobject (L, 1, WP_TYPE_DYNAMIC_RULES);
  WpObject *object = wplua_checkobject (L, 2, WP_TYPE_OBJECT);

  wp_dynamic_rules_remove_object (dr, object);
  return 0;
}

static const luaL_Reg dynamic_rules_funcs[] = {
  { "add_condition_rule", dynamic_rules_add_condition_rule },
  { "add_json_rule", dynamic_rules_add_json_rule },
  { "remove_rule", dynamic_rules_remove_rule },
  { "add_object", dynamic_rules_add_object },
  { "remove_object", dynamic_rules_remove_object },
  { NULL, NULL }
};

/* WpEventHook */

static int
event_hook_register (lua_State *L)
{
  WpEventHook *hook = wplua_checkobject (L, 1, WP_TYPE_EVENT_HOOK);
  g_autoptr (WpEventDispatcher) dispatcher =
      wp_event_dispatcher_get_instance (get_wp_core (L));
  lua_pushboolean (L, wp_event_dispatcher_register_hook (dispatcher, hook));
  return 1;
}

static int
event_hook_remove (lua_State *L)
{
  WpEventHook *hook = wplua_checkobject (L, 1, WP_TYPE_EVENT_HOOK);
  g_autoptr (WpEventDispatcher) dispatcher =
      wp_event_dispatcher_get_instance (get_wp_core (L));
  wp_event_dispatcher_unregister_hook (dispatcher, hook);
  return 0;
}

static const luaL_Reg event_hook_methods[] = {
  { "register", event_hook_register },
  { "remove", event_hook_remove },
  { NULL, NULL }
};

/* WpSimpleEventHook */

static int
simple_event_hook_new (lua_State *L)
{
  WpEventHook *hook = NULL;
  int before_size = 0, after_size = 0, i = 0;
  const gchar **before, **after;
  const gchar *name;
  GClosure *closure = NULL;

  /* discard any possible arguments after the first one to avoid
     any surprises when working with absolute stack indices below */
  lua_settop (L, 1);

  /* validate arguments */
  luaL_checktype (L, 1, LUA_TTABLE);

  if (lua_getfield (L, 1, "name") != LUA_TSTRING)
    luaL_error(L, "SimpleEventHook: expected 'name' as string");

  if (lua_getfield (L, 1, "execute") != LUA_TFUNCTION)
    luaL_error (L, "SimpleEventHook: expected 'execute' as function");

  switch (lua_getfield (L, 1, "before")) {
    case LUA_TTABLE:
      lua_len (L, -1);
      before_size = lua_tointeger (L, -1);
      lua_pop (L, 1);
      break;
    case LUA_TSTRING:
      before_size = 1;
      break;
    case LUA_TNIL:
      before_size = 0;
      break;
    default:
      luaL_error(L, "SimpleEventHook: unexpected value type for 'before'; "
          "should be table or string");
  }

  switch (lua_getfield (L, 1, "after")) {
    case LUA_TTABLE:
      lua_len (L, -1);
      after_size = lua_tointeger (L, -1);
      lua_pop (L, 1);
      break;
    case LUA_TSTRING:
      after_size = 1;
      break;
    case LUA_TNIL:
      after_size = 0;
      break;
    default:
      luaL_error(L, "SimpleEventHook: unexpected value type for 'after'; "
          "should be table or string");
  }

  /* allocate C stack space for before & after arrays */
  before = before_size > 0 ?
      (const gchar **) g_newa (gpointer, before_size + 1) : NULL;
  after = after_size > 0 ?
      (const gchar **) g_newa (gpointer, after_size + 1) : NULL;

  /* parse before */
  if (lua_type (L, 4) == LUA_TTABLE && before_size > 0) {
    i = 0;
    lua_pushnil (L);
    while (lua_next (L, 4) && i < before_size) {
      before[i++] = luaL_checkstring (L, -1);
      /* bring the key on top without popping the string value */
      lua_rotate (L, lua_gettop (L) - 1, 1);
    }
    before[i] = NULL;
  } else if (lua_type (L, 4) == LUA_TSTRING) {
    before[0] = lua_tostring (L, 4);
    before[1] = NULL;
  }

  /* parse after */
  if (lua_type (L, 5) == LUA_TTABLE && after_size > 0) {
    i = 0;
    lua_pushnil (L);
    while (lua_next (L, 5) && i < after_size) {
      after[i++] = luaL_checkstring (L, -1);
      /* bring the key on top without popping the string value */
      lua_rotate (L, lua_gettop (L) - 1, 1);
    }
    after[i] = NULL;
  } else if (lua_type (L, 5) == LUA_TSTRING) {
    after[0] = lua_tostring (L, 5);
    after[1] = NULL;
  }

  name = lua_tostring (L, 2);
  closure = wplua_function_to_closure (L, 3);

  hook = wp_simple_event_hook_new (name, before, after, closure);

  /* clear the lua stack now to make some space */
  lua_settop (L, 1);

  wplua_pushobject (L, hook);

  if (lua_getfield (L, 1, "interests") == LUA_TTABLE) {
    lua_pushnil (L);
    while (lua_next (L, -2)) {
      WpObjectInterest *interest =
          wplua_checkboxed (L, -1, WP_TYPE_OBJECT_INTEREST);
      wp_interest_event_hook_add_interest_full (WP_INTEREST_EVENT_HOOK (hook),
          wp_object_interest_ref (interest));
      lua_pop (L, 1);
    }
  }
  lua_pop (L, 1);

  return 1;
}

/* WpAsyncEventHook */

static int
async_event_hook_get_next_step (lua_State *L)
{
  WpTransition *transition = wplua_checkobject (L, 1, WP_TYPE_TRANSITION);
  guint step = luaL_checkinteger (L, 2);

  wp_trace_object (transition, "prev step: %u", step);

  if (step == WP_TRANSITION_STEP_NONE) {
    lua_pushinteger (L, WP_TRANSITION_STEP_CUSTOM_START);
    return 1;
  }

  /* step number is the value on the stack at this point */
  if (G_UNLIKELY (lua_gettable (L, lua_upvalueindex (1)) != LUA_TSTRING)) {
    wp_critical_object (transition, "unknown step number");
    lua_pushinteger (L, WP_TRANSITION_STEP_ERROR);
    return 1;
  }
  /* step string is now on the stack */
  if (G_UNLIKELY (lua_gettable (L, lua_upvalueindex (1)) != LUA_TTABLE)) {
    wp_critical_object (transition, "unknown step string");
    lua_pushinteger (L, WP_TRANSITION_STEP_ERROR);
    return 1;
  }
  lua_pushliteral (L, "next_idx");
  if (G_UNLIKELY (lua_gettable (L, -2) != LUA_TNUMBER)) {
    wp_critical_object (transition, "next_idx not found");
    lua_pushinteger (L, WP_TRANSITION_STEP_ERROR);
    return 1;
  }
  return 1;
}

static int
async_event_hook_execute_step (lua_State *L)
{
  WpTransition *transition = wplua_checkobject (L, 1, WP_TYPE_TRANSITION);
  WpEvent *event = wp_transition_get_data (transition);
  guint step = luaL_checkinteger (L, 2);
  const char *step_str = NULL;

  wp_trace_object (transition, "execute step: %u", step);

  if (G_LIKELY (step != WP_TRANSITION_STEP_ERROR)) {
    /* step_str = steps_table[step_number] */
    /* step number is the value on the stack at this point */
    if (G_UNLIKELY (lua_gettable (L, lua_upvalueindex (1)) != LUA_TSTRING)) {
      wp_critical_object (transition, "unknown step number %u", step);
      wp_transition_return_error (transition, g_error_new (WP_DOMAIN_LIBRARY,
          WP_LIBRARY_ERROR_INVARIANT, "unknown step number %u", step));
      return 0;
    }
  } else {
    /* try to execute a step called "error", if it exists */
    lua_pushliteral (L, "error");
  }
  step_str = lua_tostring (L, -1);

  /* step string is now on the stack */
  if (G_UNLIKELY (lua_gettable (L, lua_upvalueindex (1)) != LUA_TTABLE)) {
    /* it's ok if the "error" step is missing */
    if (step != WP_TRANSITION_STEP_ERROR) {
      wp_critical_object (transition, "unknown step string '%s'", step_str);
      wp_transition_return_error (transition, g_error_new (WP_DOMAIN_LIBRARY,
          WP_LIBRARY_ERROR_INVARIANT, "unknown step string '%s", step_str));
    }
    return 0;
  }

  lua_pushliteral (L, "execute");
  if (G_UNLIKELY (lua_gettable (L, -2) != LUA_TFUNCTION)) {
    wp_critical_object (transition, "no execute function defined for '%s'",
        step_str);
    wp_transition_return_error (transition, g_error_new (WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_INVARIANT, "no execute function defined for '%s'",
        step_str));
    return 0;
  }

  wplua_pushboxed (L, WP_TYPE_EVENT, wp_event_ref (event));
  wplua_pushobject (L, g_object_ref (transition));
  /* A step that raises must still complete its transition, otherwise the event
   * dispatcher keeps waiting for this hook. */
  if (G_UNLIKELY (lua_pcall (L, 2, 0, 0) != LUA_OK)) {
    wp_transition_return_error (transition, g_error_new (WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_INVARIANT, "error executing step '%s': %s",
        step_str, lua_tostring (L, -1)));
    lua_pop (L, 1);
  }
  return 0;
}

static void
async_event_hook_prepare_steps_table (lua_State *L, int steps_tbl)
{
  const char *step_str = NULL;
  int step_str_index = 0;
  int step = WP_TRANSITION_STEP_CUSTOM_START;

  steps_tbl = lua_absindex (L, steps_tbl);

  lua_pushliteral (L, "start");
  step_str_index = lua_absindex (L, -1);
  step_str = lua_tostring (L, -1);

  while (step != WP_TRANSITION_STEP_NONE) {
    /* steps[step number] = step string */
    lua_pushvalue (L, -1);
    lua_seti (L, steps_tbl, step);

    lua_pushvalue (L, -1);
    if (lua_gettable (L, steps_tbl) != LUA_TTABLE)
      luaL_error (L, "AsyncEventHook: expected '%s' in 'steps'", step_str);

    lua_pushinteger (L, step++);
    lua_setfield (L, -2, "idx");

    lua_pushliteral (L, "next");
    if (lua_gettable (L, -2) != LUA_TSTRING)
      luaL_error (L, "AsyncEventHook: expected 'next' in step '%s'", step_str);
    lua_replace (L, step_str_index);
    step_str = lua_tostring (L, step_str_index);

    if (!g_strcmp0 (step_str, "none"))
      step = WP_TRANSITION_STEP_NONE;

    lua_pushinteger (L, step);
    lua_setfield (L, -2, "next_idx");

    lua_settop (L, step_str_index);
  }

  lua_pop (L, 1);
}

static int
async_event_hook_new (lua_State *L)
{
  WpEventHook *hook = NULL;
  int before_size = 0, after_size = 0, i = 0;
  const gchar **before, **after;
  const gchar *name;
  GClosure *get_next_step = NULL;
  GClosure *execute_step = NULL;

  /* discard any possible arguments after the first one to avoid
     any surprises when working with absolute stack indices below */
  lua_settop (L, 1);

  /* validate arguments */
  luaL_checktype (L, 1, LUA_TTABLE);

  if (lua_getfield (L, 1, "name") != LUA_TSTRING)
    luaL_error(L, "AsyncEventHook: expected 'name' as string");

  if (lua_getfield (L, 1, "steps") != LUA_TTABLE)
    luaL_error (L, "AsyncEventHook: expected 'steps' as table");

  switch (lua_getfield (L, 1, "before")) {
    case LUA_TTABLE:
      lua_len (L, -1);
      before_size = lua_tointeger (L, -1);
      lua_pop (L, 1);
      break;
    case LUA_TSTRING:
      before_size = 1;
      break;
    case LUA_TNIL:
      before_size = 0;
      break;
    default:
      luaL_error(L, "AsyncEventHook: unexpected value type for 'before'; "
          "should be table or string");
  }

  switch (lua_getfield (L, 1, "after")) {
    case LUA_TTABLE:
      lua_len (L, -1);
      after_size = lua_tointeger (L, -1);
      lua_pop (L, 1);
      break;
    case LUA_TSTRING:
      after_size = 1;
      break;
    case LUA_TNIL:
      after_size = 0;
      break;
    default:
      luaL_error(L, "AsyncEventHook: unexpected value type for 'after'; "
          "should be table or string");
  }

  /* allocate C stack space for before & after arrays */
  before = before_size > 0 ?
      (const gchar **) g_newa (gpointer, before_size + 1) : NULL;
  after = after_size > 0 ?
      (const gchar **) g_newa (gpointer, after_size + 1) : NULL;

  /* parse before */
  if (lua_type (L, 4) == LUA_TTABLE && before_size > 0) {
    i = 0;
    lua_pushnil (L);
    while (lua_next (L, 4) && i < before_size) {
      before[i++] = luaL_checkstring (L, -1);
      /* bring the key on top without popping the string value */
      lua_rotate (L, lua_gettop (L) - 1, 1);
    }
    before[i] = NULL;
  } else if (lua_type (L, 4) == LUA_TSTRING) {
    before[0] = lua_tostring (L, 4);
    before[1] = NULL;
  }

  /* parse after */
  if (lua_type (L, 5) == LUA_TTABLE && after_size > 0) {
    i = 0;
    lua_pushnil (L);
    while (lua_next (L, 5) && i < after_size) {
      after[i++] = luaL_checkstring (L, -1);
      /* bring the key on top without popping the string value */
      lua_rotate (L, lua_gettop (L) - 1, 1);
    }
    after[i] = NULL;
  } else if (lua_type (L, 5) == LUA_TSTRING) {
    after[0] = lua_tostring (L, 5);
    after[1] = NULL;
  }

  name = lua_tostring (L, 2);
  async_event_hook_prepare_steps_table (L, 3);

  lua_pushvalue (L, 3); /* pass 'steps' table as upvalue */
  lua_pushcclosure (L, async_event_hook_get_next_step, 1);
  get_next_step = wplua_function_to_closure (L, -1);
  lua_pop (L, 1);

  lua_pushvalue (L, 3); /* pass 'steps' table as upvalue */
  lua_pushcclosure (L, async_event_hook_execute_step, 1);
  execute_step = wplua_function_to_closure (L, -1);
  lua_pop (L, 1);

  hook = wp_async_event_hook_new (name, before, after, get_next_step,
      execute_step);

  /* clear the lua stack now to make some space */
  lua_settop (L, 1);

  wplua_pushobject (L, hook);

  if (lua_getfield (L, 1, "interests") == LUA_TTABLE) {
    lua_pushnil (L);
    while (lua_next (L, -2)) {
      WpObjectInterest *interest =
          wplua_checkboxed (L, -1, WP_TYPE_OBJECT_INTEREST);
      wp_interest_event_hook_add_interest_full (WP_INTEREST_EVENT_HOOK (hook),
          wp_object_interest_ref (interest));
      lua_pop (L, 1);
    }
  }
  lua_pop (L, 1);

  return 1;
}

static int
transition_advance (lua_State *L)
{
  WpTransition *t = wplua_checkobject (L, 1, WP_TYPE_TRANSITION);
  wp_transition_advance (t);
  return 0;
}

static int
transition_return_error (lua_State *L)
{
  WpTransition *t = wplua_checkobject (L, 1, WP_TYPE_TRANSITION);
  const char *err = luaL_checkstring (L, 2);
  wp_transition_return_error (t, g_error_new (WP_DOMAIN_LIBRARY,
          WP_LIBRARY_ERROR_OPERATION_FAILED, "%s", err));
  return 0;
}

static const luaL_Reg transition_methods[] = {
  { "advance", transition_advance },
  { "return_error", transition_return_error },
  { NULL, NULL }
};

void
wp_lua_scripting_api_init (lua_State *L)
{
  g_autoptr (GError) error = NULL;

  luaL_newlib (L, glib_methods);
  lua_setglobal (L, "GLib");

  luaL_newlib (L, i18n_funcs);
  lua_setglobal (L, "I18n");

  luaL_newlib (L, log_funcs);
  lua_setglobal (L, "WpLog");

  luaL_newlib (L, core_funcs);
  lua_setglobal (L, "WpCore");

  luaL_newlib (L, plugin_funcs);
  lua_setglobal (L, "WpPlugin");

  luaL_newlib (L, conf_methods);
  lua_setglobal (L, "WpConf");

  luaL_newlib (L, json_utils_funcs);
  lua_setglobal (L, "JsonUtils");

  luaL_newlib (L, proc_utils_funcs);
  lua_setglobal (L, "ProcUtils");

  luaL_newlib (L, settings_methods);
  lua_setglobal (L, "WpSettings");

  luaL_newlib (L, stream_manager_methods);
  lua_setglobal (L, "WpStreamManager");

  luaL_newlib (L, stream_link_manager_methods);
  lua_setglobal (L, "WpStreamLinkManager");

  luaL_newlib (L, default_streams_methods);
  lua_setglobal (L, "WpDefaultStreams");

  luaL_newlib (L, audio_mixer_methods);
  lua_setglobal (L, "WpAudioMixer");

  luaL_newlib (L, event_dispatcher_funcs);
  lua_setglobal (L, "WpEventDispatcher");

  wp_lua_scripting_pod_init (L);
  wp_lua_scripting_json_init (L);

  wplua_register_type_methods (L, G_TYPE_SOURCE,
      NULL, source_methods);
  wplua_register_type_methods (L, WP_TYPE_CONTEXT,
      NULL, context_methods);
  wplua_register_type_methods (L, WP_TYPE_MAIN_CONTEXT,
      NULL, main_context_methods);
  wplua_register_type_methods (L, WP_TYPE_CONNECTION,
      NULL, connection_methods);
  wplua_register_type_methods (L, WP_TYPE_OBJECT,
      NULL, object_methods);
  wplua_register_type_methods (L, WP_TYPE_PROXY,
      NULL, proxy_methods);
  wplua_register_type_methods (L, WP_TYPE_GLOBAL_PROXY,
      NULL, global_proxy_methods);
  wplua_register_type_methods (L, WP_TYPE_OBJECT_INTEREST,
      object_interest_new, object_interest_methods);
  wplua_register_type_methods (L, WP_TYPE_OBJECT_MANAGER,
      object_manager_new, object_manager_methods);
  wplua_register_type_methods (L, WP_TYPE_METADATA,
      NULL, metadata_methods);
  wplua_register_type_methods (L, WP_TYPE_IMPL_METADATA,
      impl_metadata_new, impl_metadata_methods);
  wplua_register_type_methods (L, WP_TYPE_DEVICE,
      device_new, NULL);
  wplua_register_type_methods (L, WP_TYPE_SPA_DEVICE,
      spa_device_new, spa_device_methods);
  wplua_register_type_methods (L, WP_TYPE_NODE,
      node_new, node_methods);
  wplua_register_type_methods (L, WP_TYPE_IMPL_NODE,
      impl_node_new, NULL);
  wplua_register_type_methods (L, WP_TYPE_PORT,
      NULL, port_methods);
  wplua_register_type_methods (L, WP_TYPE_LINK,
      link_new, NULL);
  wplua_register_type_methods (L, WP_TYPE_STREAM,
      NULL, stream_methods);
  wplua_register_type_methods (L, WP_TYPE_AUDIO_STREAM,
      NULL, audio_stream_methods);
  wplua_register_type_methods (L, WP_TYPE_STREAM_LINK,
      NULL, stream_link_methods);

  /* the subclasses that have no methods of their own still need to be
   * registered with GObject, or `Interest { type = "VideoStream" }` finds
   * no such type: parse_gtype() looks names up with g_type_from_name() */
  g_type_ensure (WP_TYPE_VIDEO_STREAM);
  g_type_ensure (WP_TYPE_AUDIO_STREAM_LINK);
  g_type_ensure (WP_TYPE_VIDEO_STREAM_LINK);

  wplua_register_type_methods (L, WP_TYPE_CLIENT,
      NULL, client_methods);
  wplua_register_type_methods (L, WP_TYPE_PIPEWIRE_OBJECT,
      NULL, pipewire_object_methods);
  wplua_register_type_methods (L, WP_TYPE_STATE,
      state_new, state_methods);
  wplua_register_type_methods (L, WP_TYPE_STATE_METADATA,
      state_metadata_new, state_metadata_methods);
  wplua_register_type_methods (L, WP_TYPE_IMPL_MODULE,
      impl_module_new, NULL);
  wplua_register_type_methods (L, WP_TYPE_EVENT,
      NULL, event_methods);
  wplua_register_type_methods (L, WP_TYPE_EVENT_HOOK,
      NULL, event_hook_methods);
  wplua_register_type_methods (L, WP_TYPE_SIMPLE_EVENT_HOOK,
      simple_event_hook_new, NULL);
  wplua_register_type_methods (L, WP_TYPE_ASYNC_EVENT_HOOK,
      async_event_hook_new, NULL);
  wplua_register_type_methods (L, WP_TYPE_TRANSITION,
      NULL, transition_methods);
  wplua_register_type_methods (L, WP_TYPE_CONF,
      conf_new, conf_methods);
  wplua_register_type_methods (L, WP_TYPE_PROC_INFO,
      NULL, proc_info_funcs);
  wplua_register_type_methods (L, WP_TYPE_ITERATOR,
      NULL, iterator_funcs);
  wplua_register_type_methods (L, WP_TYPE_PROPERTIES,
      properties_new, properties_funcs);
  wplua_register_type_methods (L, WP_TYPE_RULES,
      rules_new, rules_funcs);
  wplua_register_type_methods (L, WP_TYPE_PERMISSION_MANAGER,
      permission_manager_new, permission_manager_funcs);
  wplua_register_type_methods (L, WP_TYPE_DYNAMIC_RULES,
      dynamic_rules_new, dynamic_rules_funcs);

  if (!wplua_load_uri (L, URI_API, &error) ||
      !wplua_pcall (L, 0, 0, &error)) {
    wp_critical ("Failed to load api: %s", error->message);
  }
}
