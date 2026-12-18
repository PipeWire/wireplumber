/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *
 * SPDX-License-Identifier: MIT
 */

#include "../common/base-test-fixture.h"

typedef enum {
  DISABLE_MANAGER,
  DESTROY_NODE,
} TestAction;

typedef struct {
  WpBaseTestFixture base;
  WpStreamManager *sm;
  WpNode *node;
  TestAction action;
} TestFixture;

static void
test_stream_manager_setup (TestFixture * f, gconstpointer data)
{
  wp_base_test_fixture_setup (&f->base, 0);
}

static void
test_stream_manager_teardown (TestFixture * f, gconstpointer data)
{
  g_clear_object (&f->node);
  g_clear_object (&f->sm);
  wp_base_test_fixture_teardown (&f->base);
}

static void
on_sync_done (WpConnection * connection, GAsyncResult * res, TestFixture * f)
{
  g_autoptr (GError) error = NULL;
  g_assert_cmpint (wp_connection_sync_finish (connection, res, &error), >=, 0);
  g_assert_no_error (error);
  g_main_loop_quit (f->base.loop);
}

static void
sync_core (TestFixture * f)
{
  wp_connection_sync (wp_core_get_connection (f->base.core), NULL,
      (GAsyncReadyCallback) on_sync_done, f);
  g_main_loop_run (f->base.loop);
}

static void
on_node_added (WpObjectManager * om, WpNode * node, TestFixture * f)
{
  /* the stream manager has requested the EnumPortConfig of the node */
  f->node = g_object_ref (node);
  if (f->action == DISABLE_MANAGER)
    wp_object_deactivate (WP_OBJECT (f->sm), WP_PLUGIN_FEATURE_ENABLED);
  else
    wp_object_deactivate (WP_OBJECT (node), WP_PROXY_FEATURE_BOUND);
  g_main_loop_quit (f->base.loop);
}

static void
on_node_activated (WpObject * node, GAsyncResult * res, TestFixture * f)
{
  g_autoptr (GError) error = NULL;
  g_assert_true (wp_object_activate_finish (node, res, &error));
  g_assert_no_error (error);
}

static void
test_stream_manager_enumerating (TestFixture * f, gconstpointer data)
{
  g_autoptr (WpObjectManager) om = NULL;
  g_autoptr (WpNode) node = NULL;
  g_autoptr (WpIterator) it = NULL;
  g_auto (GValue) val = G_VALUE_INIT;

  f->action = GPOINTER_TO_INT (data);

  {
    g_autoptr (WpTestServerLocker) lock =
        wp_test_server_locker_new (&f->base.server);

    g_assert_cmpint (pw_context_add_spa_lib (f->base.server.context,
            "audiotestsrc", "audiotestsrc/libspa-audiotestsrc"), ==, 0);
    if (!test_is_spa_lib_installed (&f->base, "audiotestsrc")) {
      g_test_skip ("The pipewire audiotestsrc factory was not found");
      return;
    }
    g_assert_nonnull (pw_context_load_module (f->base.server.context,
            "libpipewire-module-adapter", NULL, NULL));
  }

  g_assert_true (test_core_load_component (&f->base, "stream-manager",
      "built-in", NULL, NULL));
  f->sm = WP_STREAM_MANAGER (wp_plugin_find (f->base.core, "stream-manager"));
  g_assert_nonnull (f->sm);

  /* this is notified after the object manager of the stream manager */
  om = wp_object_manager_new (f->base.core);
  wp_object_manager_add_interest (om, WP_TYPE_NODE, NULL);
  wp_object_manager_request_object_features (om, WP_TYPE_NODE,
      WP_OBJECT_FEATURES_ALL);
  g_signal_connect (om, "object-added", G_CALLBACK (on_node_added), f);
  test_ensure_object_manager_is_installed (om, f->base.loop);

  node = wp_node_new_from_factory (f->base.core, "adapter",
      wp_properties_new (
          "factory.name", "audiotestsrc",
          "media.class", "Audio/Source",
          "node.name", "test-node",
          NULL));
  g_assert_nonnull (node);
  wp_object_activate (WP_OBJECT (node), WP_PIPEWIRE_OBJECT_FEATURES_MINIMAL,
      NULL, (GAsyncReadyCallback) on_node_activated, f);
  g_main_loop_run (f->base.loop);

  /* the end of the EnumPortConfig request must not create streams;
   * activating a stream takes a few round trips */
  for (guint i = 0; i < 10; i++)
    sync_core (f);
  it = wp_stream_manager_new_node_streams_iterator (f->sm, f->node);
  g_assert_false (it && wp_iterator_next (it, &val));
}

gint
main (gint argc, gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);
  wp_init (WP_INIT_ALL);

  g_test_add ("/wp/stream-manager/disable-while-enumerating", TestFixture,
      GINT_TO_POINTER (DISABLE_MANAGER), test_stream_manager_setup,
      test_stream_manager_enumerating, test_stream_manager_teardown);
  g_test_add ("/wp/stream-manager/destroy-node-while-enumerating",
      TestFixture, GINT_TO_POINTER (DESTROY_NODE), test_stream_manager_setup,
      test_stream_manager_enumerating, test_stream_manager_teardown);

  return g_test_run ();
}
