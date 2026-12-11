/* WirePlumber
 *
 * Copyright © 2022 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "../common/base-test-fixture.h"

typedef struct {
  WpBaseTestFixture base;
  GPtrArray *hooks_executed;
  GPtrArray *events;
  WpTransition *transition;
} TestFixture;

static void
test_events_setup (TestFixture *self, gconstpointer user_data)
{
  wp_base_test_fixture_setup (&self->base, 0);
  self->hooks_executed = g_ptr_array_new ();
  self->events = g_ptr_array_new ();
}

static void
test_events_teardown (TestFixture *self, gconstpointer user_data)
{
  g_clear_pointer (&self->hooks_executed, g_ptr_array_unref);
  g_clear_pointer (&self->events, g_ptr_array_unref);
  wp_base_test_fixture_teardown (&self->base);
}

#define HOOK_FUNC(x) \
  static void \
  hook_##x (WpEvent * event, TestFixture * self) \
  { \
    g_debug ("in hook_" #x); \
    g_ptr_array_add (self->hooks_executed, hook_##x); \
    g_ptr_array_add (self->events, event); \
  }

HOOK_FUNC (a)
HOOK_FUNC (b)
HOOK_FUNC (c)
HOOK_FUNC (d)

static void
hook_quit (WpEvent *event, TestFixture *self)
{
  g_debug ("in hook_quit");
  g_ptr_array_add (self->hooks_executed, hook_quit);
  g_ptr_array_add (self->events, event);
  g_main_loop_quit (self->base.loop);
}

static void
test_events_order (TestFixture *self, gconstpointer user_data)
{
  g_autoptr (WpEventDispatcher) dispatcher = NULL;
  g_autoptr (WpEventHook) hook = NULL;
  WpEvent *event1 = NULL, *event2 = NULL, *event3 = NULL, *event4;

  dispatcher = wp_event_dispatcher_get_instance (self->base.core);
  g_assert_nonnull (dispatcher);

  hook = wp_simple_event_hook_new ("hook-a", NULL, NULL,
    g_cclosure_new ((GCallback) hook_a, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  hook = wp_simple_event_hook_new ("hook-quit", NULL, NULL,
    g_cclosure_new ((GCallback) hook_quit, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "quit", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  event1 = wp_event_new ("type1", 20, NULL, NULL, NULL);
  event2 = wp_event_new ("type1", 20, NULL, NULL, NULL);
  event3 = wp_event_new ("type1", 30, NULL, NULL, NULL);
  event4 = wp_event_new ("quit",  10, NULL, NULL, NULL);
  wp_event_dispatcher_push_event (dispatcher, event1);
  wp_event_dispatcher_push_event (dispatcher, event2);
  wp_event_dispatcher_push_event (dispatcher, event3);
  wp_event_dispatcher_push_event (dispatcher, event4);

  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 4);
  g_assert_cmpint (self->events->len, == , 4);

  g_assert_true (hook_a == self->hooks_executed->pdata [0]);
  g_assert_true (event3 == self->events->pdata [0]);
  g_assert_true (hook_a == self->hooks_executed->pdata [1]);
  g_assert_true (event1 == self->events->pdata [1]);
  g_assert_true (hook_a == self->hooks_executed->pdata [2]);
  g_assert_true (event2 == self->events->pdata [2]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [3]);
  g_assert_true (event4 == self->events->pdata [3]);
}

static void
test_events_basic (TestFixture *self, gconstpointer user_data)
{
  g_autoptr (WpEventDispatcher) dispatcher = NULL;
  g_autoptr (WpEventHook) hook = NULL;
  WpEvent *event1 = NULL, *event2 = NULL, *event3 = NULL;
  const gchar **before, **after;

  dispatcher = wp_event_dispatcher_get_instance (self->base.core);
  g_assert_nonnull (dispatcher);

  before = (const gchar *[]) { "hook-d", "hook-b", NULL };
  after = (const gchar *[]) { "hook-c", NULL };
  hook = wp_simple_event_hook_new ("hook-a", before, after,
    g_cclosure_new ((GCallback) hook_a, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-b", before, after,
    g_cclosure_new ((GCallback) hook_b, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-c", before, after,
      g_cclosure_new ((GCallback) hook_c, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  /* wrong before/after dependencies shouldn't matter as this hook is not used */
  before = (const gchar *[]) { "hook-c", "hook-a", NULL };
  after = (const gchar *[]) { "hook-b", NULL };
  hook = wp_simple_event_hook_new ("hook-d", before, after,
      g_cclosure_new ((GCallback) hook_d, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type2", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = (const gchar *[]) { "hook-a", "hook-b", "hook-c", "hook-d", NULL };
  hook = wp_simple_event_hook_new ("hook-quit", before, after,
    g_cclosure_new ((GCallback) hook_quit, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type3", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  /* first event run */
  event1 = wp_event_new ("type1", 10, NULL, NULL, NULL);
  wp_event_dispatcher_push_event (dispatcher, event1);

  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_assert_cmpint (self->events->len, == , 0);
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 4);
  g_assert_cmpint (self->events->len, == , 4);
  g_assert_true (hook_c == self->hooks_executed->pdata [0]);
  g_assert_true (event1 == self->events->pdata [0]);
  g_assert_true (hook_a == self->hooks_executed->pdata [1]);
  g_assert_true (event1 == self->events->pdata [1]);
  g_assert_true (hook_b == self->hooks_executed->pdata [2]);
  g_assert_true (event1 == self->events->pdata [2]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [3]);
  g_assert_true (event1 == self->events->pdata [3]);

  g_ptr_array_remove_range (self->hooks_executed, 0, self->hooks_executed->len);
  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_ptr_array_remove_range (self->events, 0, self->events->len);
  g_assert_cmpint (self->events->len, == , 0);

  /* second event run */
  event1 = wp_event_new ("type1", 10,
    wp_properties_new ("test.prop", "some-val", NULL), NULL, NULL);
  event2 = wp_event_new ("type2", 100,
    wp_properties_new ("test.prop", "some-val", NULL), NULL, NULL);

  wp_event_dispatcher_push_event (dispatcher, event1);
  wp_event_dispatcher_push_event (dispatcher, event2);

  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_assert_cmpint (self->events->len, == , 0);
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 5);
  g_assert_cmpint (self->events->len, == , 5);
  g_assert_true (hook_d == self->hooks_executed->pdata [0]);
  g_assert_true (event2 == self->events->pdata [0]);
  g_assert_true (hook_c == self->hooks_executed->pdata [1]);
  g_assert_true (event1 == self->events->pdata [1]);
  g_assert_true (hook_a == self->hooks_executed->pdata [2]);
  g_assert_true (event1 == self->events->pdata [2]);
  g_assert_true (hook_b == self->hooks_executed->pdata [3]);
  g_assert_true (event1 == self->events->pdata [3]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [4]);
  g_assert_true (event1 == self->events->pdata [4]);

  g_ptr_array_remove_range (self->hooks_executed, 0, self->hooks_executed->len);
  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_ptr_array_remove_range (self->events, 0, self->events->len);
  g_assert_cmpint (self->events->len, == , 0);

  /* third event run */
  event1 = wp_event_new ("type1", 10,
    wp_properties_new ("test.prop", "some-val", NULL), NULL, NULL);
  event2 = wp_event_new ("type2", 100,
    wp_properties_new ("test.prop", "some-val", NULL), NULL, NULL);
  event3 = wp_event_new ("type3", 50,
    wp_properties_new ("test.prop", "some-val", NULL), NULL, NULL);

  wp_event_dispatcher_push_event (dispatcher, event3);
  wp_event_dispatcher_push_event (dispatcher, event2);
  wp_event_dispatcher_push_event (dispatcher, event1);
  wp_event_stop_processing (event1);

  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_assert_cmpint (self->events->len, == , 0);
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 2);
  g_assert_cmpint (self->events->len, == , 2);
  g_assert_true (hook_d == self->hooks_executed->pdata [0]);
  g_assert_true (event2 == self->events->pdata [0]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [1]);
  g_assert_true (event3 == self->events->pdata [1]);
}

enum {
  STEP_ONE = WP_TRANSITION_STEP_CUSTOM_START,
  STEP_TWO,
};

static guint
async_hook_get_next_step (WpTransition *transition, guint step,
  TestFixture *self)
{
  switch (step) {
  case WP_TRANSITION_STEP_NONE: return STEP_ONE;
  case STEP_ONE: return STEP_TWO;
  case STEP_TWO: return WP_TRANSITION_STEP_NONE;
  default: return WP_TRANSITION_STEP_ERROR;
  }
}

static void
async_hook_execute_step (WpTransition *transition, guint step,
  TestFixture *self)
{
  switch (step) {
  case STEP_ONE:
    g_ptr_array_add (self->hooks_executed, async_hook_execute_step);
    self->transition = transition;
    g_main_loop_quit (self->base.loop);
    break;
  case STEP_TWO:
    self->transition = NULL;
    wp_transition_advance (transition);
    break;
  default:
    g_assert_not_reached ();
  }
}

static void
test_events_async_hook (TestFixture *self, gconstpointer user_data)
{
  g_autoptr (WpEventDispatcher) dispatcher = NULL;
  g_autoptr (WpEventHook) hook = NULL;
  const gchar **before, **after;

  dispatcher = wp_event_dispatcher_get_instance (self->base.core);
  g_assert_nonnull (dispatcher);

  before = NULL;
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-a", before, after,
      g_cclosure_new ((GCallback) hook_a, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = (const gchar *[]) { "hook-quit", NULL };
  after = (const gchar *[]) { "hook-a", NULL };
  hook = wp_simple_event_hook_new ("hook-b", before, after,
      g_cclosure_new ((GCallback) hook_b, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = (const gchar *[]) { "hook-a", NULL };
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-c", before, after,
      g_cclosure_new ((GCallback) hook_c, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-quit", before, after,
      g_cclosure_new ((GCallback) hook_quit, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type3", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = (const gchar *[]) { "hook-a", NULL };
  after = (const gchar *[]) { "hook-c", NULL };
  hook = wp_async_event_hook_new ("async-test-hook", before, after,
      g_cclosure_new ((GCallback) async_hook_get_next_step, self, NULL),
      g_cclosure_new ((GCallback) async_hook_execute_step, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  wp_event_dispatcher_push_event (dispatcher,
    wp_event_new ("type1", 10, NULL, NULL, NULL));

  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 2);
  g_assert_true (hook_c == self->hooks_executed->pdata [0]);
  g_assert_true (async_hook_execute_step == self->hooks_executed->pdata [1]);

  g_assert_nonnull (self->transition);
  wp_transition_advance (self->transition);
  g_assert_null (self->transition);

  g_assert_cmpint (self->hooks_executed->len, == , 2);
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 5);
  g_assert_true (hook_c == self->hooks_executed->pdata [0]);
  g_assert_true (async_hook_execute_step == self->hooks_executed->pdata [1]);
  g_assert_true (hook_a == self->hooks_executed->pdata [2]);
  g_assert_true (hook_b == self->hooks_executed->pdata [3]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [4]);
}

static void
test_events_glob_deps (TestFixture *self, gconstpointer user_data)
{
  g_autoptr (WpEventDispatcher) dispatcher = NULL;
  g_autoptr (WpEventHook) hook = NULL;
  WpEvent *event1 = NULL;
  const gchar **before, **after;

  dispatcher = wp_event_dispatcher_get_instance (self->base.core);
  g_assert_nonnull (dispatcher);

  before = (const gchar *[]) { "*-d", "*-b", NULL };
  after = (const gchar *[]) { "hook-c", NULL };
  hook = wp_simple_event_hook_new ("hook-a", before, after,
    g_cclosure_new ((GCallback) hook_a, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-b", before, after,
    g_cclosure_new ((GCallback) hook_b, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = NULL;
  hook = wp_simple_event_hook_new ("hook-c", before, after,
      g_cclosure_new ((GCallback) hook_c, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = (const gchar *[]) { "h*-b", NULL };
  hook = wp_simple_event_hook_new ("hook-d", before, after,
      g_cclosure_new ((GCallback) hook_d, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  before = NULL;
  after = (const gchar *[]) { "hook-a", "hook-b", "hook-c", "hook-d", NULL };
  hook = wp_simple_event_hook_new ("hook-quit", before, after,
    g_cclosure_new ((GCallback) hook_quit, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  wp_event_dispatcher_register_hook (dispatcher, hook);
  g_clear_object (&hook);

  /* first event run */
  event1 = wp_event_new ("type1", 10, NULL, NULL, NULL);
  wp_event_dispatcher_push_event (dispatcher, event1);

  g_assert_cmpint (self->hooks_executed->len, == , 0);
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, == , 5);
  g_assert_true (hook_c == self->hooks_executed->pdata [0]);
  g_assert_true (hook_a == self->hooks_executed->pdata [1]);
  g_assert_true (hook_b == self->hooks_executed->pdata [2]);
  g_assert_true (hook_d == self->hooks_executed->pdata [3]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [4]);
}

static void
test_events_register_idempotent (TestFixture *self, gconstpointer user_data)
{
  g_autoptr (WpEventDispatcher) dispatcher = NULL;
  g_autoptr (WpEventHook) hook = NULL;
  g_autoptr (WpEventHook) hook_quit_h = NULL;
  g_autoptr (WpEventHook) cycle1 = NULL;
  g_autoptr (WpEventHook) cycle2 = NULL;
  dispatcher = wp_event_dispatcher_get_instance (self->base.core);
  g_assert_nonnull (dispatcher);

  hook = wp_simple_event_hook_new ("hook-a", NULL, NULL,
    g_cclosure_new ((GCallback) hook_a, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);

  /* removing a hook that is not registered does nothing */
  wp_event_dispatcher_unregister_hook (dispatcher, hook);

  /* registering twice registers the hook only once */
  g_assert_true (wp_event_dispatcher_register_hook (dispatcher, hook));
  g_assert_true (wp_event_dispatcher_register_hook (dispatcher, hook));

  hook_quit_h = wp_simple_event_hook_new ("hook-quit", NULL,
    (const gchar *[]) { "hook-a", NULL },
    g_cclosure_new ((GCallback) hook_quit, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hook_quit_h),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
  g_assert_true (wp_event_dispatcher_register_hook (dispatcher, hook_quit_h));

  wp_event_dispatcher_push_event (dispatcher,
      wp_event_new ("type1", 10, NULL, NULL, NULL));
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, ==, 2);
  g_assert_true (hook_a == self->hooks_executed->pdata [0]);
  g_assert_true (hook_quit == self->hooks_executed->pdata [1]);

  /* removing twice does nothing the second time */
  wp_event_dispatcher_unregister_hook (dispatcher, hook);
  wp_event_dispatcher_unregister_hook (dispatcher, hook);

  wp_event_dispatcher_push_event (dispatcher,
      wp_event_new ("type1", 10, NULL, NULL, NULL));
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, ==, 3);
  g_assert_true (hook_quit == self->hooks_executed->pdata [2]);

  /* registering fails on circular dependencies */
  cycle1 = wp_simple_event_hook_new ("hook-c", (const gchar *[]) { "hook-d", NULL },
    NULL, g_cclosure_new ((GCallback) hook_c, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (cycle1),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type2", NULL);
  cycle2 = wp_simple_event_hook_new ("hook-d", (const gchar *[]) { "hook-c", NULL },
    NULL, g_cclosure_new ((GCallback) hook_d, self, NULL));
  wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (cycle2),
    WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type2", NULL);
  g_assert_true (wp_event_dispatcher_register_hook (dispatcher, cycle1));
  g_assert_false (wp_event_dispatcher_register_hook (dispatcher, cycle2));
  g_assert_false (wp_event_dispatcher_register_hook (dispatcher, cycle2));
}

static void
hook_unregister_self (WpEvent *event, WpEventHook **hook)
{
  g_autoptr (WpEventDispatcher) dispatcher = NULL;
  g_object_get (*hook, "dispatcher", &dispatcher, NULL);
  wp_event_dispatcher_unregister_hook (dispatcher, *hook);
}

static void
test_events_unregister_during_dispatch (TestFixture *self, gconstpointer user_data)
{
  g_autoptr (WpEventDispatcher) dispatcher =
      wp_event_dispatcher_get_instance (self->base.core);
  g_autoptr (WpEventHook) hook = NULL;
  g_autoptr (WpEventHook) hook_quit_h = NULL;

  hook = wp_simple_event_hook_new ("hook-a", NULL, NULL,
    g_cclosure_new ((GCallback) hook_unregister_self, &hook, NULL));
  hook_quit_h = wp_simple_event_hook_new ("hook-quit", NULL,
    (const gchar *[]) { "hook-a", NULL },
    g_cclosure_new ((GCallback) hook_quit, self, NULL));

  WpEventHook *hooks[] = { hook, hook_quit_h };
  for (guint i = 0; i < G_N_ELEMENTS (hooks); i++) {
    wp_interest_event_hook_add_interest (WP_INTEREST_EVENT_HOOK (hooks[i]),
      WP_CONSTRAINT_TYPE_PW_PROPERTY, "event.type", "=s", "type1", NULL);
    g_assert_true (wp_event_dispatcher_register_hook (dispatcher, hooks[i]));
  }

  wp_event_dispatcher_push_event (dispatcher,
      wp_event_new ("type1", 10, NULL, NULL, NULL));
  g_main_loop_run (self->base.loop);
  g_assert_cmpint (self->hooks_executed->len, ==, 1);
  g_assert_true (hook_quit == self->hooks_executed->pdata [0]);
}

gint
main (gint argc, gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);
  wp_init (WP_INIT_ALL);

  g_test_add ("/wp/events/order", TestFixture, NULL,
    test_events_setup, test_events_order, test_events_teardown);
  g_test_add ("/wp/events/basic", TestFixture, NULL,
    test_events_setup, test_events_basic, test_events_teardown);
  g_test_add ("/wp/events/async_hook", TestFixture, NULL,
    test_events_setup, test_events_async_hook, test_events_teardown);
  g_test_add ("/wp/events/glob_deps", TestFixture, NULL,
    test_events_setup, test_events_glob_deps, test_events_teardown);
  g_test_add ("/wp/events/register_idempotent", TestFixture, NULL,
    test_events_setup, test_events_register_idempotent, test_events_teardown);
  g_test_add ("/wp/events/unregister_during_dispatch", TestFixture, NULL,
    test_events_setup, test_events_unregister_during_dispatch, test_events_teardown);

  return g_test_run ();
}
