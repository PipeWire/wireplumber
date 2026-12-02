/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "../common/base-test-fixture.h"

typedef struct {
  WpBaseTestFixture base;
} TestFixture;

static void
test_rules_setup (TestFixture * f, gconstpointer data)
{
  wp_base_test_fixture_setup (&f->base, 0);
}

static void
test_rules_teardown (TestFixture * f, gconstpointer data)
{
  wp_base_test_fixture_teardown (&f->base);
}

/* replaces *props with the properties updated by the rules and returns how
 * many of them were added, changed or removed, checking that the original
 * ones were not modified */
static gint
update_props (WpRules * rules, gpointer object, WpProperties ** props)
{
  g_autoptr (WpProperties) old = *props;
  g_autoptr (WpProperties) old_copy = wp_properties_copy (old);
  g_autoptr (WpIterator) it = NULL;
  g_auto (GValue) item = G_VALUE_INIT;
  gint count = 0;

  *props = object ?
      wp_rules_get_updated_object_properties (rules, object, old) :
      wp_rules_get_updated_properties (rules, old);
  g_assert_nonnull (*props);
  g_assert_true (*props != old);
  g_assert_cmpint (wp_properties_update (old_copy, old), ==, 0);
  g_assert_cmpint (wp_properties_update (old, old_copy), ==, 0);

  it = wp_properties_new_iterator (*props);
  for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
    WpPropertiesItem *pi = g_value_get_boxed (&item);
    if (g_strcmp0 (wp_properties_get (old, wp_properties_item_get_key (pi)),
            wp_properties_item_get_value (pi)) != 0)
      count++;
  }
  g_clear_pointer (&it, wp_iterator_unref);

  it = wp_properties_new_iterator (old);
  for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
    WpPropertiesItem *pi = g_value_get_boxed (&item);
    if (!wp_properties_get (*props, wp_properties_item_get_key (pi)))
      count++;
  }
  return count;
}

static WpRules *
rules_from_string_core (WpCore * core, const gchar * str)
{
  g_autoptr (WpSpaJson) json = wp_spa_json_new_from_string (str);
  g_autoptr (WpIterator) it = wp_spa_json_new_iterator (json);
  g_auto (GValue) item = G_VALUE_INIT;
  WpRules *rules = wp_rules_new (core);

  for (; wp_iterator_next (it, &item); g_value_unset (&item))
    wp_rules_add_json_rule (rules, g_value_get_boxed (&item));
  return rules;
}

static WpRules *
rules_from_string (const gchar * str)
{
  return rules_from_string_core (NULL, str);
}

static void
test_rules_get_updated_properties (void)
{
  g_autoptr (WpRules) rules = rules_from_string (
      "["
      "  {"
      "    matches = ["
      "      { device.name = \"~^alsa_card\\\\.\" device.nick = !Built-in }"
      "      { device.name = test-device }"
      "    ]"
      "    actions = { update-props = { device.matched = true } }"
      "  }"
      "  {"
      "    matches = [ { device.matched = true device.disabled = null } ]"
      "    actions = { update-props = { device.second = true } }"
      "  }"
      "]");

  /* the second rule matches the property set by the first one */
  {
    g_autoptr (WpProperties) props = wp_properties_new (
        "device.name", "alsa_card.pci-0000_00_1f.3", NULL);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 2);
    g_assert_cmpstr (wp_properties_get (props, "device.matched"), ==, "true");
    g_assert_cmpstr (wp_properties_get (props, "device.second"), ==, "true");
  }

  /* the second match object of the first rule */
  {
    g_autoptr (WpProperties) props = wp_properties_new (
        "device.name", "test-device",
        "device.disabled", "true", NULL);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 1);
    g_assert_cmpstr (wp_properties_get (props, "device.matched"), ==, "true");
    g_assert_null (wp_properties_get (props, "device.second"));
  }

  /* negated value */
  {
    g_autoptr (WpProperties) props = wp_properties_new (
        "device.name", "alsa_card.usb",
        "device.nick", "Built-in", NULL);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 0);
    g_assert_null (wp_properties_get (props, "device.matched"));
  }

  /* only the keys without a prefix or with @wp. match properties alone */
  {
    g_autoptr (WpRules) prefix_rules = rules_from_string (
        "["
        "  { matches = [ { device.name = test } ]"
        "    actions = { update-props = { a = 1 } } }"
        "  { matches = [ { @wp.device.name = test } ]"
        "    actions = { update-props = { b = 1 } } }"
        "  { matches = [ { @pw.device.name = test } ]"
        "    actions = { update-props = { c = 1 } } }"
        "  { matches = [ { @pw-global.device.name = test } ]"
        "    actions = { update-props = { d = 1 } } }"
        "]");
    g_autoptr (WpProperties) props = wp_properties_new (
        "device.name", "test", NULL);
    g_assert_cmpint (update_props (prefix_rules, NULL, &props), ==, 2);
    g_assert_cmpstr (wp_properties_get (props, "a"), ==, "1");
    g_assert_cmpstr (wp_properties_get (props, "b"), ==, "1");
    g_assert_null (wp_properties_get (props, "c"));
    g_assert_null (wp_properties_get (props, "d"));
  }
}

static gboolean
match_cb (gpointer data, const gchar * action, WpSpaJson * value,
    GError ** error)
{
  GPtrArray *actions = data;
  g_autofree gchar *str = NULL;

  if (g_str_equal (action, "fail")) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "failed");
    return FALSE;
  }

  str = wp_spa_json_to_string (value);
  g_ptr_array_add (actions, g_strdup_printf ("%s=%s", action, str));
  return TRUE;
}

static void
test_rules_match (void)
{
  g_autoptr (WpRules) rules = rules_from_string (
      "["
      "  {"
      "    matches = [ { node.name = test-node } ]"
      "    actions = { action-a = 1, action-b = { key = value } }"
      "  }"
      "  {"
      "    matches = [ { node.name = other-node } ]"
      "    actions = { action-c = 3 }"
      "  }"
      "  {"
      "    matches = [ { node.name = test-node, node.fail = true } ]"
      "    actions = { fail = true, action-d = 4 }"
      "  }"
      "]");
  g_autoptr (GPtrArray) actions = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (WpProperties) props = wp_properties_new (
      "node.name", "test-node", NULL);
  g_autoptr (GError) error = NULL;

  g_assert_true (wp_rules_match_properties (rules, props, match_cb, actions, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (actions->len, ==, 2);
  g_assert_cmpstr (g_ptr_array_index (actions, 0), ==, "action-a=1");
  g_assert_cmpstr (g_ptr_array_index (actions, 1), ==,
      "action-b={ key = value }");

  /* a callback error stops matching */
  g_ptr_array_set_size (actions, 0);
  wp_properties_set (props, "node.fail", "true");
  g_assert_false (wp_rules_match_properties (rules, props, match_cb, actions, &error));
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED);
  g_assert_cmpuint (actions->len, ==, 2);
}

static void
test_rules_malformed (void)
{
  g_autoptr (WpProperties) props = wp_properties_new (
      "node.name", "test-node", NULL);

  /* rules that are not objects or have no matches or actions are not added */
  {
    g_autoptr (WpRules) rules = wp_rules_new (NULL);
    const gchar *malformed[] = {
      "[ { matches = [ { node.name = test-node } ] } ]",
      "{ matches = [ { node.name = test-node } ] }",
      "{ actions = { update-props = { a = 1 } } }",
      "{ matches = { node.name = test-node }"
      "  actions = { update-props = { a = 1 } } }",
    };
    for (guint i = 0; i < G_N_ELEMENTS (malformed); i++) {
      g_autoptr (WpSpaJson) json = wp_spa_json_new_from_string (malformed[i]);
      g_assert_cmpuint (wp_rules_add_json_rule (rules, json), ==,
          SPA_ID_INVALID);
    }
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 0);
  }

  /* rules without actions or matches and malformed match objects, including
   * associations without a core, are skipped, and the match objects that need
   * an object never match */
  {
    g_autoptr (WpRules) rules = rules_from_string (
        "["
        "  { matches = [ { node.name = test-node } ] }"
        "  { actions = { update-props = { b = 1 } } }"
        "  {"
        "    matches = ["
        "      { @type = node, node.name = test-node }"
        "      { @associated.client.id = { pipewire.access = flatpak } }"
        "      { @gobject.bound-id = 1 }"
        "      { }"
        "    ]"
        "    actions = { update-props = { c = 1 } }"
        "  }"
        "  {"
        "    matches = [ { @typo.name = test-node } { node.name = test-node } ]"
        "    actions = { update-props = { d = 1 } }"
        "  }"
        "]");
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 1);
    g_assert_null (wp_properties_get (props, "b"));
    g_assert_null (wp_properties_get (props, "c"));
    g_assert_cmpstr (wp_properties_get (props, "d"), ==, "1");
  }

  /* the @wp. prefix is the same as no prefix */
  {
    g_autoptr (WpRules) rules = rules_from_string (
        "[ { matches = [ { @wp.node.name = test-node } ]"
        "    actions = { update-props = { e = 1 } } } ]");
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 1);
    g_assert_cmpstr (wp_properties_get (props, "e"), ==, "1");
  }

  /* "@type = properties" is the same as no @type */
  {
    g_autoptr (WpRules) rules = rules_from_string (
        "[ { matches = [ { @type = properties, node.name = test-node } ]"
        "    actions = { update-props = { f = 1 } } } ]");
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 1);
    g_assert_cmpstr (wp_properties_get (props, "f"), ==, "1");
  }
}

static void
test_rules_add_remove (void)
{
  g_autoptr (WpRules) rules = wp_rules_new (NULL);
  g_autoptr (WpObjectInterest) interest = wp_object_interest_new (
      NULL, WP_TYPE_PROPERTIES,
      WP_CONSTRAINT_TYPE_WP_PROPERTY, "node.name", "=s", "test-node", NULL);
  g_autoptr (WpObjectInterest) node_interest = wp_object_interest_new (
      NULL, WP_TYPE_NODE,
      WP_CONSTRAINT_TYPE_PW_PROPERTY, "node.name", "=s", "test-node", NULL);
  g_autoptr (WpSpaJson) actions =
      wp_spa_json_new_from_string ("{ update-props = { a = 1 } }");
  g_autoptr (WpSpaJson) json_rule = wp_spa_json_new_from_string (
      "{ matches = [ { node.name = test-node } ]"
      "  actions = { update-props = { b = 1 } } }");
  guint32 id;

  id = wp_rules_add_rule (rules, interest, actions);
  g_assert_cmpuint (id, !=, SPA_ID_INVALID);
  g_assert_cmpuint (wp_rules_add_json_rule (rules, json_rule), !=, id);

  /* interests of other types never match properties */
  g_assert_cmpuint (wp_rules_add_rule (rules, node_interest, actions), !=,
      SPA_ID_INVALID);

  {
    g_autoptr (WpProperties) props = wp_properties_new (
        "node.name", "test-node", NULL);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 2);
    g_assert_cmpstr (wp_properties_get (props, "a"), ==, "1");
    g_assert_cmpstr (wp_properties_get (props, "b"), ==, "1");
  }

  wp_rules_remove_rule (rules, id);
  {
    g_autoptr (WpProperties) props = wp_properties_new (
        "node.name", "test-node", NULL);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 1);
    g_assert_null (wp_properties_get (props, "a"));
    g_assert_cmpstr (wp_properties_get (props, "b"), ==, "1");
  }
}

static void
test_rules_object (TestFixture * f, gconstpointer data)
{
  g_autoptr (WpRules) rules = rules_from_string (
      "["
      "  { matches = [ { @type = core, test = 1 } ]"
      "    actions = { update-props = { a = 1 } } }"
      "  { matches = [ { @type = node, test = 1 } ]"
      "    actions = { update-props = { b = 1 } } }"
      "  { matches = [ { test = 1 } ]"
      "    actions = { update-props = { c = 1 } } }"
      "  { matches = [ { @gobject.active-features = 0 } ]"
      "    actions = { update-props = { d = 1 } } }"
      "  { matches = [ { @gobject.active-features = !0 } ]"
      "    actions = { update-props = { e = 1 } } }"
      "]");

  /* the type and the GObject properties of the object are matched */
  {
    g_autoptr (WpProperties) props = wp_properties_new ("test", "1", NULL);
    g_assert_cmpint (
        update_props (rules, f->base.core, &props), ==, 3);
    g_assert_cmpstr (wp_properties_get (props, "a"), ==, "1");
    g_assert_null (wp_properties_get (props, "b"));
    g_assert_cmpstr (wp_properties_get (props, "c"), ==, "1");
    g_assert_null (wp_properties_get (props, "d"));
    g_assert_cmpstr (wp_properties_get (props, "e"), ==, "1");
  }

  /* without an object, only the properties are matched */
  {
    g_autoptr (WpProperties) props = wp_properties_new ("test", "1", NULL);
    update_props (rules, NULL, &props);
    g_assert_null (wp_properties_get (props, "a"));
    g_assert_null (wp_properties_get (props, "b"));
    g_assert_cmpstr (wp_properties_get (props, "c"), ==, "1");
    g_assert_null (wp_properties_get (props, "d"));
  }
}

static gboolean
count_cb (gpointer data, const gchar * action, WpSpaJson * value,
    GError ** error)
{
  (*(gint *) data)++;
  return TRUE;
}

static void
test_rules_object_properties (TestFixture * f, gconstpointer data)
{
  guint32 client_id = wp_connection_get_own_bound_id (
      wp_core_get_connection (f->base.core));
  g_autoptr (WpObjectManager) om = wp_object_manager_new (f->base.core);
  g_autoptr (WpClient) client = NULL;
  g_autoptr (WpProperties) client_props = NULL;
  g_autoptr (WpProperties) props = NULL;
  g_autofree gchar *str = g_strdup_printf (
      "[{ matches = [{ @type = client, @gobject.bound-id = %u, object.id = %u }]"
      "   actions = { update-props = { matched = true } } }]",
      client_id, client_id);
  g_autoptr (WpRules) rules = rules_from_string (str);
  gint count = 0;

  wp_object_manager_add_interest (om, WP_TYPE_CLIENT,
      WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u", client_id, NULL);
  wp_object_manager_request_object_features (om, WP_TYPE_CLIENT,
      WP_OBJECT_FEATURES_ALL);
  test_ensure_object_manager_is_installed (om, f->base.loop);
  client = wp_object_manager_lookup (om, WP_TYPE_CLIENT, NULL);
  g_assert_nonnull (client);
  client_props = wp_pipewire_object_get_properties (WP_PIPEWIRE_OBJECT (client));

  /* without properties, a copy of the ones of the client is matched */
  props = wp_rules_get_updated_object_properties (rules, client, NULL);
  g_assert_cmpstr (wp_properties_get (props, "matched"), ==, "true");
  g_assert_cmpstr (wp_properties_get (props, "object.id"), ==,
      wp_properties_get (client_props, "object.id"));
  g_assert_null (wp_properties_get (client_props, "matched"));

  g_assert_true (wp_rules_match_object (rules, client, NULL, count_cb, &count,
      NULL));
  g_assert_cmpint (count, ==, 1);

  /* the extra properties override the ones of the client */
  {
    g_autoptr (WpProperties) extra = wp_properties_new ("object.id", "0", NULL);
    g_clear_pointer (&props, wp_properties_unref);
    props = wp_rules_get_updated_object_properties (rules, client, extra);
    g_assert_null (wp_properties_get (props, "matched"));
  }

  /* and only the keys without a prefix or with @wp. match them */
  {
    g_autoptr (WpRules) access_rules = rules_from_string (
        "["
        "  { matches = [ { access = flatpak } ]"
        "    actions = { update-props = { a = 1 } } }"
        "  { matches = [ { @wp.access = flatpak } ]"
        "    actions = { update-props = { b = 1 } } }"
        "  { matches = [ { @pw.access = flatpak } ]"
        "    actions = { update-props = { c = 1 } } }"
        "  { matches = [ { @pw-global.access = flatpak } ]"
        "    actions = { update-props = { d = 1 } } }"
        "]");
    g_autoptr (WpProperties) extra = wp_properties_new (
        "access", "flatpak", NULL);
    g_clear_pointer (&props, wp_properties_unref);
    props = wp_rules_get_updated_object_properties (access_rules, client,
        extra);
    g_assert_cmpstr (wp_properties_get (props, "access"), ==, "flatpak");
    g_assert_cmpstr (wp_properties_get (props, "a"), ==, "1");
    g_assert_cmpstr (wp_properties_get (props, "b"), ==, "1");
    g_assert_null (wp_properties_get (props, "c"));
    g_assert_null (wp_properties_get (props, "d"));
  }
}

static void
test_rules_stream (TestFixture * f, gconstpointer data)
{
  g_autoptr (WpRules) rules = rules_from_string (
      "["
      "  { matches = [ { @type = stream, application.name = test } ]"
      "    actions = { update-props = { media.role = Music } } }"
      "  { matches = [ { @gobject.port-group = playback, media.role = Music } ]"
      "    actions = { update-props = { matched = true, application.name = null } } }"
      "  { matches = [ { application.name = null } ]"
      "    actions = { update-props = { removed = true } } }"
      "]");
  g_autoptr (WpProperties) stream_props = wp_properties_new (
      "application.name", "test", "media.role", "Movie", NULL);
  g_autoptr (WpStream) stream = g_object_new (WP_TYPE_AUDIO_STREAM,
      "core", f->base.core,
      "properties", stream_props,
      "port-group", "playback",
      NULL);
  g_autoptr (WpProperties) props = NULL;

  /* the rules match the values set or removed by the previous ones, not the
   * ones of the stream */
  props = wp_rules_get_updated_object_properties (rules, stream, NULL);
  g_assert_cmpstr (wp_properties_get (props, "media.role"), ==, "Music");
  g_assert_cmpstr (wp_properties_get (props, "matched"), ==, "true");
  g_assert_null (wp_properties_get (props, "application.name"));
  g_assert_cmpstr (wp_properties_get (props, "removed"), ==, "true");
  g_assert_cmpstr (wp_properties_get (stream_props, "media.role"), ==,
      "Movie");
}

static void
test_rules_associated (TestFixture * f, gconstpointer data)
{
  guint32 client_id = wp_connection_get_own_bound_id (
      wp_core_get_connection (f->base.core));
  g_autofree gchar *str = g_strdup_printf (
      "[{ matches = [{ @associated.client.id = { @type = client, "
      "object.id = %u } }] actions = { update-props = { owned = true } } }]",
      client_id);
  g_autofree gchar *client_id_str = g_strdup_printf ("%u", client_id);

  /* the registry has the globals once the core is in sync */
  wp_connection_sync (wp_core_get_connection (f->base.core), NULL,
      (GAsyncReadyCallback) test_core_done_cb, &f->base);
  g_main_loop_run (f->base.loop);

  /* the properties refer to the client of this core */
  {
    g_autoptr (WpRules) rules = rules_from_string_core (f->base.core, str);
    g_autoptr (WpCore) core = wp_rules_get_core (rules);
    g_autoptr (WpProperties) props = wp_properties_new (
        "client.id", client_id_str, NULL);
    g_assert_true (core == f->base.core);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 1);
    g_assert_cmpstr (wp_properties_get (props, "owned"), ==, "true");

    /* global 0 is the core, not a client */
    wp_properties_set (props, "client.id", "0");
    wp_properties_set (props, "owned", NULL);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 0);
  }

  /* without a core, match objects with associations are skipped */
  {
    g_autoptr (WpRules) rules = rules_from_string (str);
    g_autoptr (WpCore) core = wp_rules_get_core (rules);
    g_autoptr (WpProperties) props = wp_properties_new (
        "client.id", client_id_str, NULL);
    g_assert_null (core);
    g_assert_cmpint (update_props (rules, NULL, &props), ==, 0);
  }
}

gint
main (gint argc, gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);
  wp_init (WP_INIT_ALL);

  g_test_add_func ("/wp/rules/get_updated_properties",
      test_rules_get_updated_properties);
  g_test_add_func ("/wp/rules/match", test_rules_match);
  g_test_add_func ("/wp/rules/malformed", test_rules_malformed);
  g_test_add_func ("/wp/rules/add-remove", test_rules_add_remove);
  g_test_add ("/wp/rules/object", TestFixture, NULL,
      test_rules_setup, test_rules_object, test_rules_teardown);
  g_test_add ("/wp/rules/object-properties", TestFixture, NULL,
      test_rules_setup, test_rules_object_properties, test_rules_teardown);
  g_test_add ("/wp/rules/stream", TestFixture, NULL,
      test_rules_setup, test_rules_stream, test_rules_teardown);
  g_test_add ("/wp/rules/associated", TestFixture, NULL,
      test_rules_setup, test_rules_associated, test_rules_teardown);

  return g_test_run ();
}
