/* WirePlumber
 *
 * Copyright © 2021 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "../common/base-test-fixture.h"

/* a plain object to register on the core, so that the object manager has
   something to hand out that is not a proxy to a PipeWire global */
struct _TestDummy
{
  GObject parent;
  gchar *name;
};

G_DECLARE_FINAL_TYPE (TestDummy, test_dummy, TEST, DUMMY, GObject)
G_DEFINE_TYPE (TestDummy, test_dummy, G_TYPE_OBJECT)

enum { PROP_0, PROP_NAME };

static void
test_dummy_init (TestDummy * self)
{
}

static void
test_dummy_finalize (GObject * object)
{
  TestDummy *self = TEST_DUMMY (object);
  g_clear_pointer (&self->name, g_free);
  G_OBJECT_CLASS (test_dummy_parent_class)->finalize (object);
}

static void
test_dummy_get_property (GObject * object, guint prop_id, GValue * value,
    GParamSpec * pspec)
{
  TestDummy *self = TEST_DUMMY (object);

  switch (prop_id) {
  case PROP_NAME:
    g_value_set_string (value, self->name);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    break;
  }
}

static void
test_dummy_set_property (GObject * object, guint prop_id, const GValue * value,
    GParamSpec * pspec)
{
  TestDummy *self = TEST_DUMMY (object);

  switch (prop_id) {
  case PROP_NAME:
    g_clear_pointer (&self->name, g_free);
    self->name = g_value_dup_string (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    break;
  }
}

static void
test_dummy_class_init (TestDummyClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;

  object_class->finalize = test_dummy_finalize;
  object_class->get_property = test_dummy_get_property;
  object_class->set_property = test_dummy_set_property;

  g_object_class_install_property (object_class, PROP_NAME,
      g_param_spec_string ("name", "name", "name", NULL,
          G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));
}

static void
test_register_dummy (WpCore * core, const gchar * name)
{
  wp_registry_register_object (wp_core_get_registry (core),
      g_object_new (test_dummy_get_type (), "name", name, NULL));
}

typedef struct {
  WpBaseTestFixture base;
  WpObjectManager *om;
} TestFixture;

static void
test_om_setup (TestFixture *self, gconstpointer user_data)
{
  wp_base_test_fixture_setup (&self->base, WP_BASE_TEST_FLAG_CLIENT_CORE);
}

static void
test_om_teardown (TestFixture *self, gconstpointer user_data)
{
  wp_base_test_fixture_teardown (&self->base);
}

static void
test_om_interest_on_pw_props (TestFixture *f, gconstpointer user_data)
{
  g_autoptr (WpNode) node = NULL;
  g_autoptr (WpObjectManager) om = NULL;

  /* load modules on the server side */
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

  /* export node on the client core */
  node = wp_node_new_from_factory (f->base.client_core,
      "adapter",
      wp_properties_new (
          "factory.name", "audiotestsrc",
          "node.name", "Test Source",
          "test.answer", "42",
          NULL));
  g_assert_nonnull (node);

  test_object_activate (&f->base, WP_OBJECT (node), WP_OBJECT_FEATURES_ALL);

  /* ensure the base core is in sync */
  wp_connection_sync (wp_core_get_connection (f->base.core),
      NULL, (GAsyncReadyCallback) test_core_done_cb, f);
  g_main_loop_run (f->base.loop);

  /* request that node from the base core */
  om = wp_object_manager_new (f->base.core);
  wp_object_manager_add_interest (om, WP_TYPE_NODE,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "node.name", "=s", "Test Source",
      WP_CONSTRAINT_TYPE_PW_PROPERTY, "test.answer", "=s", "42",
      NULL);
  test_ensure_object_manager_is_installed (om, f->base.loop);

  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 1);
  g_clear_object (&om);

  /* request "test.answer" to be absent... this will not match */
  om = wp_object_manager_new (f->base.core);
  wp_object_manager_add_interest (om, WP_TYPE_NODE,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "node.name", "=s", "Test Source",
      WP_CONSTRAINT_TYPE_PW_PROPERTY, "test.answer", "-",
      NULL);
  test_ensure_object_manager_is_installed (om, f->base.loop);

  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 0);
}

static WpNode *
test_create_node (TestFixture *f, const gchar *factory, const gchar *name)
{
  /* spa-node-factory exposes the ports right away */
  WpNode *node = wp_node_new_from_factory (f->base.client_core,
      "spa-node-factory",
      wp_properties_new (
          "factory.name", factory,
          "node.name", name,
          NULL));
  g_assert_nonnull (node);

  test_object_activate (&f->base, WP_OBJECT (node), WP_PROXY_FEATURE_BOUND);
  return node;
}

static guint
test_count_objects (WpObjectManager *om, GType type)
{
  g_autoptr (WpIterator) it =
      wp_object_manager_new_filtered_iterator (om, type, NULL);
  g_auto (GValue) value = G_VALUE_INIT;
  guint n = 0;

  for (; wp_iterator_next (it, &value); g_value_unset (&value))
    n++;
  return n;
}

static void
test_om_interest_associated (TestFixture *f, gconstpointer user_data)
{
  g_autoptr (WpNode) source = NULL;
  g_autoptr (WpNode) other = NULL;
  g_autoptr (WpObjectManager) om = NULL;
  g_autoptr (WpObjectManager) all_ports_om = NULL;
  g_autofree gchar *pid_str = g_strdup_printf ("%d", getpid ());
  WpObjectInterest *interest;

  /* load modules on the server side */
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
            "libpipewire-module-spa-node-factory", NULL, NULL));
  }

  source = test_create_node (f, "audiotestsrc", "Test Source");
  other = test_create_node (f, "audiotestsrc", "Other Source");

  /* ensure the base core is in sync */
  wp_connection_sync (wp_core_get_connection (f->base.core),
      NULL, (GAsyncReadyCallback) test_core_done_cb, f);
  g_main_loop_run (f->base.loop);

  /* both nodes have output ports */
  all_ports_om = wp_object_manager_new (f->base.core);
  wp_object_manager_add_interest (all_ports_om, WP_TYPE_PORT, NULL);
  test_ensure_object_manager_is_installed (all_ports_om, f->base.loop);
  g_assert_cmpuint (test_count_objects (all_ports_om, WP_TYPE_PORT), >, 0);

  /* the output ports of "Test Source" */
  om = wp_object_manager_new (f->base.core);
  interest = wp_object_interest_new (f->base.core, WP_TYPE_PORT,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "port.direction", "=s", "out",
      NULL);
  wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new (NULL, WP_TYPE_NODE,
          WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "node.name", "=s", "Test Source",
          NULL));
  wp_object_manager_add_interest_full (om, interest);
  test_ensure_object_manager_is_installed (om, f->base.loop);

  g_assert_cmpuint (test_count_objects (om, WP_TYPE_NODE), ==, 0);
  g_assert_cmpuint (test_count_objects (om, WP_TYPE_PORT), >, 0);
  g_assert_null (wp_object_manager_lookup (om, WP_TYPE_PORT,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "node.id", "!u",
      wp_proxy_get_bound_id (WP_PROXY (source)),
      NULL));
  g_assert_cmpuint (test_count_objects (om, WP_TYPE_PORT), <,
      test_count_objects (all_ports_om, WP_TYPE_PORT));
  g_clear_object (&om);

  /* a port cannot belong to both nodes */
  om = wp_object_manager_new (f->base.core);
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
  wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new (NULL, WP_TYPE_NODE,
          WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "node.name", "=s", "Test Source",
          NULL));
  wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new (NULL, WP_TYPE_NODE,
          WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "node.name", "=s", "Other Source",
          NULL));
  wp_object_manager_add_interest_full (om, interest);
  test_ensure_object_manager_is_installed (om, f->base.loop);

  g_assert_cmpuint (test_count_objects (om, WP_TYPE_PORT), ==, 0);
  g_clear_object (&om);

  /* the ports of the nodes owned by a client of this process, and of no
     other process */
  for (guint i = 0; i < 2; i++) {
    WpObjectInterest *node_interest =
        wp_object_interest_new_type (f->base.core, WP_TYPE_NODE);
    wp_object_interest_add_associated (node_interest, "client.id",
        wp_object_interest_new (NULL, WP_TYPE_CLIENT,
            WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "pipewire.sec.pid",
            i == 0 ? "=s" : "!s", pid_str,
            NULL));
    om = wp_object_manager_new (f->base.core);
    interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
    wp_object_interest_add_associated (interest, "node.id",
        node_interest);
    wp_object_manager_add_interest_full (om, interest);
    test_ensure_object_manager_is_installed (om, f->base.loop);

    g_assert_cmpuint (test_count_objects (om, WP_TYPE_PORT), ==,
        i == 0 ? test_count_objects (all_ports_om, WP_TYPE_PORT) : 0);
    g_clear_object (&om);
  }
}

static void
test_om_quit_loop (WpObjectManager *om, TestFixture *f)
{
  g_main_loop_quit (f->base.loop);
}

static void
test_om_interest_has_referenced (TestFixture *f, gconstpointer user_data)
{
  g_autoptr (WpObjectInterest) interest = NULL;
  g_autoptr (WpObjectInterest) node_interest = NULL;

  /* associated objects only */
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
  g_assert_false (wp_object_interest_has_referenced (interest));
  g_assert_true (wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new_type (NULL, WP_TYPE_NODE)));
  g_assert_false (wp_object_interest_has_referenced (interest));
  g_clear_pointer (&interest, wp_object_interest_unref);

  /* referenced objects of an associated interest */
  node_interest = wp_object_interest_new_type (f->base.core, WP_TYPE_NODE);
  g_assert_true (wp_object_interest_add_referenced (node_interest,
      "link.input.node", wp_object_interest_new_type (NULL, WP_TYPE_LINK)));
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
  g_assert_true (wp_object_interest_add_associated (interest, "node.id",
      g_steal_pointer (&node_interest)));
  g_assert_true (wp_object_interest_has_referenced (interest));
}

static void
test_om_interest_referenced (TestFixture *f, gconstpointer user_data)
{
  g_autoptr (WpNode) node = NULL;
  g_autoptr (WpObjectManager) om = NULL;
  g_autoptr (WpClient) client = NULL;
  WpObjectInterest *interest;

  /* load modules on the server side */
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
            "libpipewire-module-spa-node-factory", NULL, NULL));
  }

  /* the clients that own a node */
  om = wp_object_manager_new (f->base.core);
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_CLIENT);
  wp_object_interest_add_referenced (interest, "client.id",
      wp_object_interest_new_type (NULL, WP_TYPE_NODE));
  wp_object_manager_add_interest_full (om, interest);
  test_ensure_object_manager_is_installed (om, f->base.loop);
  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 0);

  g_signal_connect (om, "objects-changed", G_CALLBACK (test_om_quit_loop), f);

  /* the client starts matching when the node appears after it */
  node = test_create_node (f, "audiotestsrc", "Test Source");
  g_main_loop_run (f->base.loop);
  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 1);

  client = wp_object_manager_lookup (om, WP_TYPE_CLIENT,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "object.id", "=u",
      wp_connection_get_own_bound_id (
          wp_core_get_connection (f->base.client_core)),
      NULL);
  g_assert_nonnull (client);

  /* and stops matching when the node is removed */
  g_clear_object (&node);
  g_main_loop_run (f->base.loop);
  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 0);
}

static void
test_om_interest_associated_validate (TestFixture *f, gconstpointer user_data)
{
  g_autoptr (WpObjectInterest) interest = NULL;
  g_autoptr (WpObjectInterest) node_interest = NULL;
  g_autoptr (GError) error = NULL;

  /* associations need a core */
  interest = wp_object_interest_new_type (NULL, WP_TYPE_PORT);
  g_assert_false (wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new_type (NULL, WP_TYPE_NODE)));
  g_assert_true (wp_object_interest_validate (interest, &error));
  g_assert_no_error (error);
  g_clear_pointer (&interest, wp_object_interest_unref);

  /* the referred object must be a global */
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
  wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new_type (NULL, WP_TYPE_PROPERTIES));
  g_assert_false (wp_object_interest_validate (interest, &error));
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVARIANT);
  g_clear_error (&error);
  g_clear_pointer (&interest, wp_object_interest_unref);

  /* the referred global is checked only on its global properties */
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
  wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new (NULL, WP_TYPE_NODE,
          WP_CONSTRAINT_TYPE_PW_PROPERTY, "media.class", "=s", "Audio/Sink",
          NULL));
  g_assert_false (wp_object_interest_validate (interest, &error));
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVARIANT);
  g_clear_error (&error);
  g_clear_pointer (&interest, wp_object_interest_unref);

  /* the rules apply to nested associations too */
  node_interest = wp_object_interest_new_type (f->base.core, WP_TYPE_NODE);
  wp_object_interest_add_associated (node_interest, "device.id",
      wp_object_interest_new (NULL, WP_TYPE_DEVICE,
          WP_CONSTRAINT_TYPE_PW_PROPERTY, "device.name", "=s", "test",
          NULL));
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_PORT);
  wp_object_interest_add_associated (interest, "node.id",
      g_steal_pointer (&node_interest));
  g_assert_false (wp_object_interest_validate (interest, &error));
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVARIANT);
  g_clear_error (&error);
  g_clear_pointer (&interest, wp_object_interest_unref);

  /* any object can have associations, and they can be nested */
  node_interest = wp_object_interest_new_type (f->base.core, WP_TYPE_NODE);
  wp_object_interest_add_associated (node_interest, "device.id",
      wp_object_interest_new_type (NULL, WP_TYPE_DEVICE));
  interest = wp_object_interest_new_type (f->base.core, WP_TYPE_OBJECT);
  wp_object_interest_add_associated (interest, "node.id",
      g_steal_pointer (&node_interest));
  g_assert_true (wp_object_interest_validate (interest, &error));
  g_assert_no_error (error);
  g_clear_pointer (&interest, wp_object_interest_unref);

  /* the object itself can have any constraints */
  interest = wp_object_interest_new (f->base.core, WP_TYPE_PORT,
      WP_CONSTRAINT_TYPE_PW_PROPERTY, "port.direction", "=s", "in",
      NULL);
  wp_object_interest_add_associated (interest, "node.id",
      wp_object_interest_new (NULL, WP_TYPE_NODE,
          WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "media.class", "=s", "Audio/Sink",
          NULL));
  g_assert_true (wp_object_interest_validate (interest, &error));
  g_assert_no_error (error);
}

static void
test_om_iterate_remove (TestFixture *f, gconstpointer user_data)
{
  g_autoptr (WpObjectManager) om = NULL;

  test_register_dummy (f->base.core, "4321");
  test_register_dummy (f->base.core, "2345");
  test_register_dummy (f->base.core, "1234");
  test_register_dummy (f->base.core, "1234");

  om = wp_object_manager_new (f->base.core);
  wp_object_manager_add_interest (om, test_dummy_get_type (), NULL);
  test_ensure_object_manager_is_installed (om, f->base.loop);

  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 4);

  /* remove half of the objects while iterating the object manager that
     contains them; the iteration must not be disturbed by the removals */
  {
    g_autoptr (WpIterator) it = wp_object_manager_new_iterator (om);
    g_auto (GValue) value = G_VALUE_INIT;
    while (wp_iterator_next (it, &value)) {
      TestDummy *dummy = g_value_get_object (&value);
      g_assert_true (TEST_IS_DUMMY (dummy));
      if (!g_strcmp0 (dummy->name, "1234"))
        wp_registry_remove_object (wp_core_get_registry (f->base.core), dummy);
      g_value_unset (&value);
    }
  }

  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, 2);
  g_assert_null (wp_object_manager_lookup (om, test_dummy_get_type (),
      WP_CONSTRAINT_TYPE_G_PROPERTY, "name", "=s", "1234", NULL));
}

static void
test_om_setup_no_connect (TestFixture *self, gconstpointer user_data)
{
  wp_base_test_fixture_setup (&self->base, WP_BASE_TEST_FLAG_DONT_CONNECT);
}

static void
test_om_count_objects (WpObjectManager *om, GAsyncResult *res, guint *n_objects)
{
  g_assert_true (wp_object_activate_finish (WP_OBJECT (om), res, NULL));
  *n_objects = wp_object_manager_get_n_objects (om);
}

static void
test_om_install_before_connect (TestFixture *f, gconstpointer user_data)
{
  WpCore *core = f->base.core;
  g_autoptr (WpObjectManager) om = NULL;
  guint n_objects = G_MAXUINT;

  om = wp_object_manager_new (core);
  wp_object_manager_add_interest (om, WP_TYPE_FACTORY, NULL);
  wp_object_manager_add_interest (om, WP_TYPE_CLIENT, NULL);
  wp_object_activate (WP_OBJECT (om), WP_OBJECT_MANAGER_FEATURE_INSTALLED,
      NULL, (GAsyncReadyCallback) test_om_count_objects, &n_objects);
  test_object_activate (&f->base, WP_OBJECT (core), WP_CORE_FEATURE_CONNECTED);
  while (n_objects == G_MAXUINT)
    g_main_context_iteration (f->base.context, TRUE);

  /* it had all the objects already when it was installed */
  g_assert_cmpuint (n_objects, >, 0);
  wp_connection_sync (wp_core_get_connection (core), NULL,
      (GAsyncReadyCallback) test_core_done_cb, &f->base);
  g_main_loop_run (f->base.loop);
  g_assert_cmpuint (wp_object_manager_get_n_objects (om), ==, n_objects);
}

gint
main (gint argc, gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);
  wp_init (WP_INIT_ALL);

  g_test_add ("/wp/om/interest-on-pw-props", TestFixture, NULL,
      test_om_setup, test_om_interest_on_pw_props, test_om_teardown);
  g_test_add ("/wp/om/interest-associated", TestFixture, NULL,
      test_om_setup, test_om_interest_associated, test_om_teardown);
  g_test_add ("/wp/om/interest-has-referenced", TestFixture, NULL,
      test_om_setup, test_om_interest_has_referenced, test_om_teardown);
  g_test_add ("/wp/om/interest-referenced", TestFixture, NULL,
      test_om_setup, test_om_interest_referenced, test_om_teardown);
  g_test_add ("/wp/om/interest-associated-validate", TestFixture, NULL,
      test_om_setup, test_om_interest_associated_validate, test_om_teardown);
  g_test_add ("/wp/om/iterate-remove", TestFixture, NULL,
      test_om_setup, test_om_iterate_remove, test_om_teardown);
  g_test_add ("/wp/om/install-before-connect", TestFixture, NULL,
      test_om_setup_no_connect, test_om_install_before_connect,
      test_om_teardown);

  return g_test_run ();
}
