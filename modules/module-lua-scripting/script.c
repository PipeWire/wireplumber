/* WirePlumber
 *
 * Copyright © 2022 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "script.h"
#include <pipewire/keys.h>

#define WP_LOCAL_LOG_TOPIC log_topic_lua_scripting
WP_LOG_TOPIC_EXTERN (log_topic_lua_scripting)

/*
 * This is a WpPlugin subclass that wraps a single lua script and acts like
 * a handle for that script. When enabled, through the WpObject activation
 * mechanism, the script is executed. It then provides an API for the script
 * to declare when it has finished its activation procedure, which can be
 * asynchronous (this is Script.finish_activation in Lua).
 * When disabled, this class destroys the global environment that was used
 * in the Lua engine for executing that script, effectively destroying all
 * objects that were held in Lua as global variables.
 */

struct _WpLuaScript
{
  WpPlugin parent;

  GWeakRef lua_engine;
  gchar *filename;
  WpSpaJson *args;

  WpLuaState *lua_state;

  /* objects activated by this script; not owned */
  GHashTable *activated_objects;
};

enum {
  PROP_0,
  PROP_LUA_ENGINE,
  PROP_FILENAME,
  PROP_ARGUMENTS,
  N_PROPS,
};

static GParamSpec *properties[N_PROPS] = { NULL, };

G_DEFINE_TYPE (WpLuaScript, wp_lua_script, WP_TYPE_PLUGIN)

static void
wp_lua_script_init (WpLuaScript * self)
{
  g_weak_ref_init (&self->lua_engine, NULL);
  self->activated_objects = g_hash_table_new (NULL, NULL);
}

static void
on_activated_object_finalized (gpointer data, GObject * object)
{
  WpLuaScript *self = data;
  g_hash_table_remove (self->activated_objects, object);
}

void
wp_lua_script_add_activated_object (WpLuaScript * self, WpObject * object)
{
  if (g_hash_table_add (self->activated_objects, object))
    g_object_weak_ref (G_OBJECT (object), on_activated_object_finalized, self);
}

/* deactivating also aborts pending activations, which would otherwise keep
   the objects alive after the script is gone */
static void
wp_lua_script_deactivate_objects (WpLuaScript * self)
{
  GHashTableIter iter;
  gpointer object;

  while (g_hash_table_size (self->activated_objects) > 0) {
    g_hash_table_iter_init (&iter, self->activated_objects);
    g_hash_table_iter_next (&iter, &object, NULL);
    g_hash_table_iter_remove (&iter);
    g_object_weak_unref (object, on_activated_object_finalized, self);

    g_autoptr (WpObject) ref = g_object_ref (object);
    wp_object_deactivate (ref, WP_OBJECT_FEATURES_ALL);
  }
}

static void
wp_lua_script_cleanup (WpLuaScript * self)
{
  /* LUA_REGISTRYINDEX[self] = nil */
  if (self->lua_state) {
    lua_State *L = wplua_state_get (self->lua_state);
    lua_pushnil (L);
    lua_rawsetp (L, LUA_REGISTRYINDEX, self);
  }

  /* Release the strong reference of the Lua state so that the script's global
   * variables are released when deactivating the script */
  g_clear_object (&self->lua_state);
}

static void
wp_lua_script_finalize (GObject * object)
{
  WpLuaScript *self = WP_LUA_SCRIPT (object);

  GHashTableIter iter;
  gpointer o;

  g_hash_table_iter_init (&iter, self->activated_objects);
  while (g_hash_table_iter_next (&iter, &o, NULL))
    g_object_weak_unref (o, on_activated_object_finalized, self);
  g_clear_pointer (&self->activated_objects, g_hash_table_unref);
  g_weak_ref_clear (&self->lua_engine);
  g_clear_pointer (&self->filename, g_free);
  g_clear_pointer (&self->args, wp_spa_json_unref);

  G_OBJECT_CLASS (wp_lua_script_parent_class)->finalize (object);
}

static void
wp_lua_script_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpLuaScript *self = WP_LUA_SCRIPT (object);

  switch (property_id) {
  case PROP_LUA_ENGINE:
    g_weak_ref_set (&self->lua_engine, g_value_get_pointer (value));
    break;
  case PROP_FILENAME:
    self->filename = g_value_dup_string (value);
    break;
  case PROP_ARGUMENTS:
    self->args = g_value_dup_boxed (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static gboolean
wp_lua_script_check_async_activation (WpLuaScript * self)
{
  gboolean ret;
  lua_State *L;

  g_return_val_if_fail (self->lua_state, FALSE);
  L = wplua_state_get (self->lua_state);

  lua_rawgetp (L, LUA_REGISTRYINDEX, self);
  lua_pushliteral (L, "Script");
  lua_gettable (L, -2);
  lua_pushliteral (L, "async_activation");
  lua_gettable (L, -2);
  ret = lua_toboolean (L, -1);
  lua_pop (L, 3);
  return ret;
}

static void
wp_lua_script_detach_transition (WpLuaScript * self)
{
  lua_State *L;

  g_return_if_fail (self->lua_state);
  L = wplua_state_get (self->lua_state);

  lua_rawgetp (L, LUA_REGISTRYINDEX, self);
  lua_pushliteral (L, "Script");
  lua_gettable (L, -2);
  lua_pushliteral (L, "__transition");
  lua_pushnil (L);
  lua_settable (L, -3);
  lua_pop (L, 2);
}

static int
script_finish_activation (lua_State * L)
{
  WpLuaScript *self;

  luaL_checktype (L, 1, LUA_TTABLE);

  lua_pushliteral (L, "__self");
  lua_gettable (L, 1);
  luaL_checktype (L, -1, LUA_TLIGHTUSERDATA);
  self = WP_LUA_SCRIPT ((gpointer) lua_topointer (L, -1));
  lua_pop (L, 2);

  wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
  return 0;
}

static int
script_finish_activation_with_error (lua_State * L)
{
  WpTransition *transition = NULL;
  const char *msg = NULL;

  luaL_checktype (L, 1, LUA_TTABLE);
  msg = luaL_checkstring (L, 2);

  lua_pushliteral (L, "__transition");
  lua_gettable (L, 1);
  if (lua_type (L, -1) == LUA_TLIGHTUSERDATA)
    transition = WP_TRANSITION ((gpointer) lua_topointer (L, -1));
  lua_pop (L, 2);

  if (transition)
    wp_transition_return_error (transition, g_error_new (WP_DOMAIN_LIBRARY,
        WP_LIBRARY_ERROR_OPERATION_FAILED, "%s", msg));
  return 0;
}

static const luaL_Reg script_api_methods[] = {
  { "finish_activation", script_finish_activation },
  { "finish_activation_with_error", script_finish_activation_with_error },
  { NULL, NULL }
};

static int
wp_lua_script_sandbox (lua_State *L)
{
  luaL_checktype (L, 1, LUA_TLIGHTUSERDATA); // self
  luaL_checktype (L, 2, LUA_TLIGHTUSERDATA); // transition
  luaL_checktype (L, 3, LUA_TFUNCTION); // the script chunk

  /* create unique environment for this script */
  lua_getglobal (L, "create_sandbox_env");
  lua_call (L, 0, 1);

  /* create "Script" API */
  lua_pushliteral (L, "Script");
  luaL_newlib (L, script_api_methods);
  lua_pushliteral (L, "__self");
  lua_pushvalue (L, 1);
  lua_settable (L, -3);
  lua_pushliteral (L, "__transition");
  lua_pushvalue (L, 2);
  lua_settable (L, -3);
  lua_settable (L, -3);

  /* store the environment */
  /* LUA_REGISTRYINDEX[self] = env */
  lua_pushvalue (L, 1); // self
  lua_pushvalue (L, -2); // the table returned by create_sandbox_env
  lua_rawset (L, LUA_REGISTRYINDEX);

  /* set it as the 1st upvalue (_ENV) on the loaded script chunk (at index 3) */
  lua_setupvalue (L, 3, 1);

  /* anything remaining on the stack are function arguments */
  int nargs = lua_gettop (L) - 3;

  /* execute script */
  lua_call (L, nargs, 0);
  return 0;
}

static void
wp_lua_script_enable (WpPlugin * plugin, WpTransition * transition)
{
  WpLuaScript *self = WP_LUA_SCRIPT (plugin);
  g_autoptr (GError) error = NULL;
  int top, nargs = 3;
  lua_State *L;

  /* Hold a strong reference of the Lua state while the script is activated */
  self->lua_state = g_weak_ref_get (&self->lua_engine);
  if (!self->lua_state) {
    error = g_error_new (WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "No lua state open; lua-scripting plugin is not enabled");
    wp_transition_return_error (transition, g_steal_pointer (&error));
    return;
  }
  L = wplua_state_get (self->lua_state);

  top = lua_gettop (L);
  lua_pushcfunction (L, wp_lua_script_sandbox);
  lua_pushlightuserdata (L, self);
  lua_pushlightuserdata (L, transition);

  /* load script */
  if (!wplua_load_path (L, self->filename, &error)) {
    lua_settop (L, top);
    wp_transition_return_error (transition, g_steal_pointer (&error));
    wp_lua_script_cleanup (self);
    return;
  }

  /* push script arguments */
  if (self->args) {
    wplua_pushboxed (L, WP_TYPE_SPA_JSON, wp_spa_json_ref (self->args));
    nargs++;
  }

  /* execute script */
  GObject *prev_owner = wplua_get_owner (L);
  wplua_set_owner (L, G_OBJECT (self));
  gboolean ok = wplua_pcall (L, nargs, 0, &error);
  wplua_set_owner (L, prev_owner);
  if (!ok) {
    lua_settop (L, top);
    wp_transition_return_error (transition, g_steal_pointer (&error));
    wp_lua_script_cleanup (self);
    return;
  }

  if (!wp_lua_script_check_async_activation (self)) {
    wp_lua_script_detach_transition (self);
    wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
  } else {
    g_signal_connect_object (transition, "notify::completed",
        (GCallback) wp_lua_script_detach_transition, self, G_CONNECT_SWAPPED);
  }

  lua_settop (L, top);
}

static void
wp_lua_script_disable (WpPlugin * plugin)
{
  WpLuaScript *self = WP_LUA_SCRIPT (plugin);
  wp_lua_script_deactivate_objects (self);
  wp_lua_script_cleanup (self);
}

static void
wp_lua_script_class_init (WpLuaScriptClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpPluginClass *plugin_class = (WpPluginClass *) klass;

  object_class->finalize = wp_lua_script_finalize;
  object_class->set_property = wp_lua_script_set_property;

  plugin_class->enable = wp_lua_script_enable;
  plugin_class->disable = wp_lua_script_disable;

  properties[PROP_LUA_ENGINE] = g_param_spec_pointer ("lua-engine", "lua-engine", "lua-engine",
      G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  properties[PROP_FILENAME] = g_param_spec_string ("filename", "filename", "filename", NULL,
      G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  properties[PROP_ARGUMENTS] = g_param_spec_boxed ("arguments", "arguments", "arguments",
      WP_TYPE_SPA_JSON,
      G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);
}
