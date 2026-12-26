/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "wplua.h"
#include "private.h"
#include <wp/wp.h>

/* This structure is added to a lua global and it's only referenced from there;
   When the lua_State closes, it is unrefed and its finalize function below
   invalidates all the closures so that nothing attempts to call into a lua
   function after the state is closed */
typedef struct _WpLuaClosureStore WpLuaClosureStore;
struct _WpLuaClosureStore
{
  GPtrArray *closures;
  WpContext *context;
  GSource *gc_source;
  int gc_threshold;  /* in KB */
};

static WpLuaClosureStore *
_wplua_closure_store_new (void)
{
  WpLuaClosureStore *self = g_rc_box_new (WpLuaClosureStore);
  self->closures = g_ptr_array_new ();
  self->context = NULL;
  self->gc_source = NULL;
  self->gc_threshold = 0;
  return self;
}

static void
_wplua_closure_store_finalize (WpLuaClosureStore * self)
{
  for (guint i = self->closures->len; i > 0; i--) {
    GClosure *c = g_ptr_array_index (self->closures, i-1);
    g_closure_ref (c);
    g_closure_invalidate (c);
    g_ptr_array_remove_index_fast (self->closures, i-1);
    g_closure_unref (c);
  }
  g_ptr_array_unref (self->closures);
  if (self->gc_source)
    g_source_destroy (self->gc_source);
  g_clear_pointer (&self->gc_source, g_source_unref);
  g_clear_object (&self->context);
}

static WpLuaClosureStore *
_wplua_closure_store_ref (WpLuaClosureStore * self)
{
  return g_rc_box_acquire (self);
}

static void
_wplua_closure_store_unref (WpLuaClosureStore * self)
{
  g_rc_box_release_full (self, (GDestroyNotify) _wplua_closure_store_finalize);
}

G_DEFINE_BOXED_TYPE(WpLuaClosureStore, _wplua_closure_store,
    _wplua_closure_store_ref, _wplua_closure_store_unref)

static WpLuaClosureStore *
_wplua_get_closure_store (lua_State *L)
{
  WpLuaClosureStore *store;
  lua_pushliteral (L, "wplua_closures");
  lua_gettable (L, LUA_REGISTRYINDEX);
  store = wplua_toboxed (L, -1);
  lua_pop (L, 1);
  return store;
}

static void
_wplua_collect_garbage (lua_State *L, WpLuaClosureStore *store)
{
  lua_gc (L, LUA_GCCOLLECT, 0);
  store->gc_threshold = lua_gc (L, LUA_GCCOUNT, 0) * 2;
}

static gboolean
_wplua_idle_collect_garbage (gpointer data)
{
  lua_State *L = data;
  WpLuaClosureStore *store = _wplua_get_closure_store (L);

  g_clear_pointer (&store->gc_source, g_source_unref);
  _wplua_collect_garbage (L, store);
  return G_SOURCE_REMOVE;
}

/* Scripts destroy objects by dropping their references, so always collect the
   garbage soon after running Lua code, but only once when the loop is idle */
static void
_wplua_schedule_garbage_collection (lua_State *L, WpLuaClosureStore *store)
{
  if (store->context && !store->gc_source)
    wp_context_idle_add (store->context, &store->gc_source,
        _wplua_idle_collect_garbage, L, NULL);
}

typedef struct _WpLuaClosure WpLuaClosure;
struct _WpLuaClosure
{
  GClosure closure;
  int func_ref;
  GPtrArray *closures;
  GWeakRef owner;
};

static void
_wplua_closure_marshal (GClosure *closure, GValue *return_value,
    guint n_param_values, const GValue *param_values,
    gpointer invocation_hint, gpointer marshal_data)
{
  static int reentrant = 0;
  lua_State *L = closure->data;
  int func_ref = ((WpLuaClosure *) closure)->func_ref;

  /* invalid closure, skip it */
  if (func_ref == LUA_NOREF || func_ref == LUA_REFNIL)
    return;

  /* stop the garbage collector */
  if (reentrant == 0)
    lua_gc (L, LUA_GCSTOP, 0);

  /* push the function */
  lua_rawgeti (L, LUA_REGISTRYINDEX, func_ref);

  /* push arguments */
  for (guint i = 0; i < n_param_values; i++)
    wplua_gvalue_to_lua (L, &param_values[i]);

  /* call in protected mode, on behalf of the owner of the closure */
  GObject *prev_owner = wplua_get_owner (L);
  g_autoptr (GObject) owner = g_weak_ref_get (&((WpLuaClosure *) closure)->owner);
  wplua_set_owner (L, owner);
  reentrant++;
  int res = _wplua_pcall (L, n_param_values, return_value ? 1 : 0);
  reentrant--;
  wplua_set_owner (L, prev_owner);

  /* handle the result */
  if (res == LUA_OK && return_value) {
    wplua_lua_to_gvalue (L, -1, return_value);
    lua_pop (L, 1);
  }

  /* clean up */
  WpLuaClosureStore *store = _wplua_get_closure_store (L);
  _wplua_schedule_garbage_collection (L, store);
  if (reentrant == 0) {
    /* limit the garbage that piles up while the loop is busy */
    if (lua_gc (L, LUA_GCCOUNT, 0) >= store->gc_threshold)
      _wplua_collect_garbage (L, store);
    lua_gc (L, LUA_GCRESTART, 0);
  }
}

static void
_wplua_closure_invalidate (lua_State *L, WpLuaClosure *c)
{
  wp_trace_boxed (G_TYPE_CLOSURE, c, "invalidated");
  luaL_unref (L, LUA_REGISTRYINDEX, c->func_ref);
  c->func_ref = LUA_NOREF;
}

static void
_wplua_closure_finalize (lua_State *L, WpLuaClosure *c)
{
  g_ptr_array_remove_fast (c->closures, c);
  g_ptr_array_unref (c->closures);
  g_weak_ref_clear (&c->owner);
}

GClosure *
wplua_checkclosure (lua_State *L, int idx)
{
  luaL_checktype (L, idx, LUA_TFUNCTION);
  return wplua_function_to_closure (L, idx);
}

/**
 * wplua_function_to_closure:
 *
 * Make a GClosure out of a Lua function at index @em idx
 *
 * Returns: (transfer floating): the new closure
 */
GClosure *
wplua_function_to_closure (lua_State *L, int idx)
{
  g_return_val_if_fail (lua_isfunction(L, idx), NULL);

  GClosure *c = g_closure_new_simple (sizeof (WpLuaClosure), L);
  WpLuaClosure *wlc = (WpLuaClosure *) c;
  WpLuaClosureStore *store;

  lua_pushvalue (L, idx);
  wlc->func_ref = luaL_ref (L, LUA_REGISTRYINDEX);
  g_weak_ref_init (&wlc->owner, wplua_get_owner (L));

  wp_trace_boxed (G_TYPE_CLOSURE, c, "created, func_ref = %d", wlc->func_ref);

  g_closure_set_marshal (c, _wplua_closure_marshal);
  g_closure_add_invalidate_notifier (c, L,
      (GClosureNotify) _wplua_closure_invalidate);
  g_closure_add_finalize_notifier (c, L,
      (GClosureNotify) _wplua_closure_finalize);

  /* keep a weak ref of the closure in the store's array,
     so that we can invalidate the closure when lua_State closes;
     keep a strong ref of the array in the closure so that
     _wplua_closure_finalize() works even after the state is closed */
  store = _wplua_get_closure_store (L);
  g_ptr_array_add (store->closures, c);
  wlc->closures = g_ptr_array_ref (store->closures);

  return c;
}

void
_wplua_init_closure (lua_State *L)
{
  lua_pushliteral (L, "wplua_closures");
  wplua_pushboxed (L,
      _wplua_closure_store_get_type (),
      _wplua_closure_store_new ());
  lua_settable (L, LUA_REGISTRYINDEX);
}

/* sets the context where the garbage is collected when idle; without it, the
   garbage is only collected when the memory has doubled */
void
wplua_set_context (lua_State *L, WpContext *context)
{
  WpLuaClosureStore *store = _wplua_get_closure_store (L);
  g_set_object (&store->context, context);
}

/* the owner is the object on whose behalf Lua code runs; closures remember the
   owner they were created under and run under it again */
void
wplua_set_owner (lua_State *L, GObject *owner)
{
  lua_pushliteral (L, "wplua_owner");
  lua_pushlightuserdata (L, owner);
  lua_settable (L, LUA_REGISTRYINDEX);
}

GObject *
wplua_get_owner (lua_State *L)
{
  GObject *owner;
  lua_pushliteral (L, "wplua_owner");
  lua_gettable (L, LUA_REGISTRYINDEX);
  owner = lua_touserdata (L, -1);
  lua_pop (L, 1);
  return owner;
}
