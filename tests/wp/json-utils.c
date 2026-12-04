/* WirePlumber
 *
 * Copyright © 2023 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "../common/test-log.h"

static void
test_match_rules_update_properties (void)
{
  static const gchar * const rules_json_string =
      "["
      "  {"
      "    matches = ["
      "      {"
      "        device.name = \"~alsa_card.*\""
      "      }"
      "    ]"
      "    actions = {"
      "      update-props = {"
      "        api.alsa.use-acp = true"
      "        api.acp.auto-port = false"
      "      }"
      "    }"
      "  }"
      "  {"
      "    matches = ["
      "      {"
      "        node.name = \"alsa_output.0.my-alsa-device\""
      "      }"
      "    ]"
      "    actions = {"
      "      update-props = {"
      "        audio.rate = 96000"
      "        node.description = \"My ALSA Node\""
      "        media.class = null"
      "      }"
      "    }"
      "  }"
      "]";

  g_autoptr (WpSpaJson) rules = wp_spa_json_new_wrap_stringn (rules_json_string,
      strlen (rules_json_string));
  g_assert_nonnull (rules);

  /* Unmatched */
  {
    g_autoptr (WpProperties) match_props = NULL;

    match_props = wp_properties_new (
        "device.name", "unmatched-device-name",
        NULL);

    g_assert_cmpint (wp_json_utils_match_rules_update_properties (rules, match_props), ==, 0);
  }

  /* Match regex with props filled */
  {
    g_autoptr (WpProperties) match_props = NULL;
    const gchar *str = NULL;

    match_props = wp_properties_new (
        "device.name", "alsa_card_0.my-alsa-device",
        NULL);
    g_assert_nonnull (match_props);

    str = wp_properties_get (match_props, "device.name");
    g_assert_cmpstr (str, ==, "alsa_card_0.my-alsa-device");
    str = wp_properties_get (match_props, "api.alsa.use-acp");
    g_assert_null (str);
    str = wp_properties_get (match_props, "api.acp.auto-port");
    g_assert_null (str);

    g_assert_cmpint (wp_json_utils_match_rules_update_properties (rules, match_props), ==, 2);

    str = wp_properties_get (match_props, "device.name");
    g_assert_cmpstr (str, ==, "alsa_card_0.my-alsa-device");
    str = wp_properties_get (match_props, "api.alsa.use-acp");
    g_assert_cmpstr (str, ==, "true");
    str = wp_properties_get (match_props, "api.acp.auto-port");
    g_assert_cmpstr (str, ==, "false");
  }

  /* Match equal with props filled */
  {
    g_autoptr (WpProperties) match_props = NULL;
    const gchar *str = NULL;

    match_props = wp_properties_new (
        "node.name", "alsa_output.0.my-alsa-device",
        NULL);
    g_assert_nonnull (match_props);

    str = wp_properties_get (match_props, "node.name");
    g_assert_cmpstr (str, ==, "alsa_output.0.my-alsa-device");
    str = wp_properties_get (match_props, "audio.rate");
    g_assert_null (str);
    str = wp_properties_get (match_props, "node.description");
    g_assert_null (str);
    str = wp_properties_get (match_props, "media.class");
    g_assert_null (str);

    g_assert_cmpint (wp_json_utils_match_rules_update_properties (rules, match_props), ==, 2);

    str = wp_properties_get (match_props, "node.name");
    g_assert_cmpstr (str, ==, "alsa_output.0.my-alsa-device");
    str = wp_properties_get (match_props, "audio.rate");
    g_assert_cmpstr (str, ==, "96000");
    str = wp_properties_get (match_props, "node.description");
    g_assert_cmpstr (str, ==, "My ALSA Node");
    str = wp_properties_get (match_props, "media.class");
    g_assert_null (str);
  }

  /* Match equal with 1 prop updated */
  {
    g_autoptr (WpProperties) match_props = NULL;
    const gchar *str = NULL;

    match_props = wp_properties_new (
        "node.name", "alsa_output.0.my-alsa-device",
        "audio.rate", "96000",
        "node.description", "Test",
        NULL);
    g_assert_nonnull (match_props);

    str = wp_properties_get (match_props, "node.name");
    g_assert_cmpstr (str, ==, "alsa_output.0.my-alsa-device");
    str = wp_properties_get (match_props, "audio.rate");
    g_assert_cmpstr (str, ==, "96000");
    str = wp_properties_get (match_props, "node.description");
    g_assert_cmpstr (str, ==, "Test");
    str = wp_properties_get (match_props, "media.class");
    g_assert_null (str);

    g_assert_cmpint (wp_json_utils_match_rules_update_properties (rules, match_props), ==, 1);

    str = wp_properties_get (match_props, "node.name");
    g_assert_cmpstr (str, ==, "alsa_output.0.my-alsa-device");
    str = wp_properties_get (match_props, "audio.rate");
    g_assert_cmpstr (str, ==, "96000");
    str = wp_properties_get (match_props, "node.description");
    g_assert_cmpstr (str, ==, "My ALSA Node");
    str = wp_properties_get (match_props, "media.class");
    g_assert_null (str);
  }

  /* Match equal with prop deleted */
  {
    g_autoptr (WpProperties) match_props = NULL;
    const gchar *str = NULL;

    match_props = wp_properties_new (
        "node.name", "alsa_output.0.my-alsa-device",
        "media.class", "Audio/Sink",
        "audio.rate", "48000",
        "node.description", "Test",
        NULL);
    g_assert_nonnull (match_props);

    str = wp_properties_get (match_props, "node.name");
    g_assert_cmpstr (str, ==, "alsa_output.0.my-alsa-device");
    str = wp_properties_get (match_props, "audio.rate");
    g_assert_cmpstr (str, ==, "48000");
    str = wp_properties_get (match_props, "node.description");
    g_assert_cmpstr (str, ==, "Test");
    str = wp_properties_get (match_props, "media.class");
    g_assert_cmpstr (str, ==, "Audio/Sink");

    g_assert_cmpint (wp_json_utils_match_rules_update_properties (rules, match_props), ==, 3);

    str = wp_properties_get (match_props, "node.name");
    g_assert_cmpstr (str, ==, "alsa_output.0.my-alsa-device");
    str = wp_properties_get (match_props, "audio.rate");
    g_assert_cmpstr (str, ==, "96000");
    str = wp_properties_get (match_props, "node.description");
    g_assert_cmpstr (str, ==, "My ALSA Node");
    str = wp_properties_get (match_props, "media.class");
    g_assert_null (str);
  }
}

static gboolean
match_rules_cb (gpointer data, const gchar * action, WpSpaJson * value,
    GError ** error)
{
  WpProperties *match_props = data;

  if (g_str_equal (action, "update-props")) {
    wp_properties_update_from_json (match_props, value);
  }
  else if (g_str_equal (action, "set-answer")) {
    g_autofree gchar *str = wp_spa_json_to_string (value);
    wp_properties_set (match_props, "answer.universe", str);
  }
  else if (g_str_equal (action, "generate-error")) {
    g_autofree gchar *str = wp_spa_json_parse_string (value);
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
        "error: %s", str);
    return FALSE;
  }
  else if (g_str_equal (action, "set-description")) {
    g_autofree gchar *str = wp_spa_json_parse_string (value);
    wp_properties_set (match_props, "device.description", str);
  }

  return TRUE;
}

static void
test_match_rules (void)
{
  static const gchar * const rules_json_string =
      "["
      "  {"
      "    matches = ["
      "      {"
      "        device.name = \"~alsa_card.*\""
      "      }"
      "    ]"
      "    actions = {"
      "      update-props = {"
      "        device.name = alsa_card.1"
      "        api.acp.auto-port = false"
      "      }"
      "      set-answer = 42"
      "    }"
      "  }"
      "  {"
      "    matches = ["
      "      {"
      "        test.error = true"
      "      }"
      "    ]"
      "    actions = {"
      "      generate-error = \"test.error is true\""
      "    }"
      "  }"
      "  {"
      "    matches = ["
      "      {"
      "        device.name = \"alsa_card.1\""
      "      }"
      "    ]"
      "    actions = {"
      "      set-description = \"My ALSA Device\""
      "    }"
      "  }"
      "]";

  g_autoptr (WpSpaJson) rules = wp_spa_json_new_wrap_stringn (rules_json_string,
      strlen (rules_json_string));
  g_assert_nonnull (rules);

  /* no error */
  {
    g_autoptr (GError) error = NULL;
    g_autoptr (WpProperties) match_props = NULL;
    const gchar *str = NULL;

    match_props = wp_properties_new (
        "device.name", "alsa_card.0",
        "test.error", "false",
        NULL);

    str = wp_properties_get (match_props, "device.name");
    g_assert_cmpstr (str, ==, "alsa_card.0");
    str = wp_properties_get (match_props, "api.acp.auto-port");
    g_assert_null (str);
    str = wp_properties_get (match_props, "answer.universe");
    g_assert_null (str);
    str = wp_properties_get (match_props, "test.error");
    g_assert_cmpstr (str, ==, "false");
    str = wp_properties_get (match_props, "device.description");
    g_assert_null (str);

    g_assert_true (wp_json_utils_match_rules (rules, match_props, match_rules_cb,
        match_props, &error));
    g_assert_no_error (error);

    str = wp_properties_get (match_props, "device.name");
    g_assert_cmpstr (str, ==, "alsa_card.1");
    str = wp_properties_get (match_props, "api.acp.auto-port");
    g_assert_cmpstr (str, ==, "false");
    str = wp_properties_get (match_props, "answer.universe");
    g_assert_cmpstr (str, ==, "42");
    str = wp_properties_get (match_props, "test.error");
    g_assert_cmpstr (str, ==, "false");
    str = wp_properties_get (match_props, "device.description");
    g_assert_cmpstr (str, ==, "My ALSA Device");
  }

  /* with error */
  {
    g_autoptr (GError) error = NULL;
    g_autoptr (WpProperties) match_props = NULL;
    const gchar *str = NULL;

    match_props = wp_properties_new (
        "device.name", "alsa_card.256",
        "test.error", "true",
        NULL);

    str = wp_properties_get (match_props, "device.name");
    g_assert_cmpstr (str, ==, "alsa_card.256");
    str = wp_properties_get (match_props, "api.acp.auto-port");
    g_assert_null (str);
    str = wp_properties_get (match_props, "answer.universe");
    g_assert_null (str);
    str = wp_properties_get (match_props, "test.error");
    g_assert_cmpstr (str, ==, "true");
    str = wp_properties_get (match_props, "device.description");
    g_assert_null (str);

    g_assert_false (wp_json_utils_match_rules (rules, match_props, match_rules_cb,
        match_props, &error));
    g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED);
    g_assert_cmpstr (error->message, ==, "error: test.error is true");

    str = wp_properties_get (match_props, "device.name");
    g_assert_cmpstr (str, ==, "alsa_card.1");
    str = wp_properties_get (match_props, "api.acp.auto-port");
    g_assert_cmpstr (str, ==, "false");
    str = wp_properties_get (match_props, "answer.universe");
    g_assert_cmpstr (str, ==, "42");
    str = wp_properties_get (match_props, "test.error");
    g_assert_cmpstr (str, ==, "true");
    str = wp_properties_get (match_props, "device.description");
    g_assert_null (str);
  }
}

/* An object with typed GObject properties; it is never activated */
struct _WpTestObject
{
  WpObject parent;
  gchar *name;
  gint count;
  gboolean enabled;
};

enum {
  PROP_0,
  PROP_NAME,
  PROP_COUNT,
  PROP_ENABLED,
};

G_DECLARE_FINAL_TYPE (WpTestObject, wp_test_object, WP, TEST_OBJECT, WpObject)
G_DEFINE_TYPE (WpTestObject, wp_test_object, WP_TYPE_OBJECT)

static void
wp_test_object_init (WpTestObject * self)
{
}

static void
wp_test_object_deactivate (WpObject * object, WpObjectFeatures features)
{
}

static void
wp_test_object_finalize (GObject * object)
{
  g_free (WP_TEST_OBJECT (object)->name);
  G_OBJECT_CLASS (wp_test_object_parent_class)->finalize (object);
}

static void
wp_test_object_get_property (GObject * object, guint id, GValue * value,
    GParamSpec * pspec)
{
  WpTestObject *self = WP_TEST_OBJECT (object);

  switch (id) {
  case PROP_NAME:
    g_value_set_string (value, self->name);
    break;
  case PROP_COUNT:
    g_value_set_int (value, self->count);
    break;
  case PROP_ENABLED:
    g_value_set_boolean (value, self->enabled);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
  }
}

static void
wp_test_object_set_property (GObject * object, guint id, const GValue * value,
    GParamSpec * pspec)
{
  WpTestObject *self = WP_TEST_OBJECT (object);

  switch (id) {
  case PROP_NAME:
    g_free (self->name);
    self->name = g_value_dup_string (value);
    break;
  case PROP_COUNT:
    self->count = g_value_get_int (value);
    break;
  case PROP_ENABLED:
    self->enabled = g_value_get_boolean (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
  }
}

static void
wp_test_object_class_init (WpTestObjectClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpObjectClass *wpobject_class = (WpObjectClass *) klass;

  wpobject_class->deactivate = wp_test_object_deactivate;
  object_class->finalize = wp_test_object_finalize;
  object_class->get_property = wp_test_object_get_property;
  object_class->set_property = wp_test_object_set_property;

  g_object_class_install_property (object_class, PROP_NAME,
      g_param_spec_string ("name", "name", "name", NULL,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (object_class, PROP_COUNT,
      g_param_spec_int ("count", "count", "count", G_MININT, G_MAXINT, 0,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (object_class, PROP_ENABLED,
      g_param_spec_boolean ("enabled", "enabled", "enabled", FALSE,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
}

static WpObjectInterest *
interest_from_json (const gchar * str, GError ** error)
{
  g_autoptr (WpSpaJson) json = wp_spa_json_new_from_string (str);
  return wp_json_utils_match_to_interest (json, NULL, error);
}

static gboolean
interest_matches_props (WpObjectInterest * i, WpProperties * props,
    WpProperties * global_props)
{
  return wp_object_interest_matches_full (i, 0, WP_TYPE_NODE, NULL, NULL,
      props, global_props) == WP_INTEREST_MATCH_ALL;
}

static void
test_match_to_interest (void)
{
  g_autoptr (WpProperties) props = NULL;
  g_autoptr (WpProperties) global_props = NULL;
  g_autoptr (WpTestObject) object = NULL;
  g_autoptr (WpObjectInterest) i = NULL;
  g_autoptr (GError) error = NULL;

  props = wp_properties_new (
      "node.name", "alsa_output.pci-0000",
      "media.class", "Audio/Sink",
      "node.nick", "null",
      "wp.custom", "x",
      NULL);
  global_props = wp_properties_new (
      "node.name", "alsa_output.pci-0000",
      "media.class", "Audio/Source",
      "global.only", "g",
      NULL);

  i = interest_from_json ("{ @type = node, media.class = \"Audio/Sink\" }",
      &error);
  g_assert_no_error (error);
  g_assert_true (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  /* keys match the PipeWire properties first, then the global ones */
  i = interest_from_json ("{ media.class = \"Audio/Source\" }", &error);
  g_assert_no_error (error);
  g_assert_false (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  i = interest_from_json ("{ global.only = g }", &error);
  g_assert_no_error (error);
  g_assert_true (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  i = interest_from_json ("{ @wp.global.only = g }", &error);
  g_assert_no_error (error);
  g_assert_true (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  /* modifiers, all in one object */
  i = interest_from_json ("{"
      "  media.class = !Audio/Source"
      "  node.name = \"~^alsa_output\\\\.\""
      "  @pw.media.class = !~Source$"
      "  media.role = null"
      "  node.nick = !null"
      "  @pw-global.node.name = ~^alsa_"
      "  wp.custom = x"
      "}", &error);
  g_assert_no_error (error);
  g_assert_true (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  /* quoted "null" is a string, not absence */
  i = interest_from_json ("{ node.nick = \"null\" }", &error);
  g_assert_no_error (error);
  g_assert_true (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  i = interest_from_json ("{ @pw-global.media.class = ~Sink }", &error);
  g_assert_no_error (error);
  g_assert_false (interest_matches_props (i, props, global_props));
  g_clear_pointer (&i, wp_object_interest_unref);

  /* typed GObject properties */
  object = g_object_new (wp_test_object_get_type (),
      "name", "toast", "count", -30, "enabled", TRUE, NULL);
  i = interest_from_json ("{"
      "  @type = TestObject"
      "  @gobject.name = ~^to"
      "  @gobject.count = -30"
      "  @gobject.enabled = true"
      "  @gobject.toast = null"
      "}", &error);
  g_assert_no_error (error);
  g_assert_true (wp_object_interest_matches (i, object));
  g_clear_pointer (&i, wp_object_interest_unref);

  i = interest_from_json ("{ @gobject.enabled = !true }", &error);
  g_assert_no_error (error);
  g_assert_false (wp_object_interest_matches (i, object));
  g_clear_pointer (&i, wp_object_interest_unref);

  /* keys without a prefix never match GObject properties */
  i = interest_from_json ("{ name = toast }", &error);
  g_assert_no_error (error);
  g_assert_false (wp_object_interest_matches (i, object));
  g_clear_pointer (&i, wp_object_interest_unref);

  /* errors */
  i = interest_from_json ("[{ media.class = Audio/Sink }]", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT);
  g_assert_null (i);
  g_clear_error (&error);

  /* empty objects never match in JSON rules */
  i = interest_from_json ("{ }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT);
  g_assert_null (i);
  g_clear_error (&error);

  /* without @type, properties alone match too */
  i = interest_from_json ("{ media.class = \"Audio/Sink\" }", &error);
  g_assert_no_error (error);
  g_assert_cmphex (wp_object_interest_matches_full (i, 0, WP_TYPE_PROPERTIES,
      NULL, NULL, props, NULL), ==, WP_INTEREST_MATCH_ALL);
  g_clear_pointer (&i, wp_object_interest_unref);

  i = interest_from_json ("{ @typo.media.class = Audio/Sink }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT);
  g_assert_null (i);
  g_clear_error (&error);

  i = interest_from_json ("{ @type = nonexistent }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT);
  g_assert_null (i);
  g_clear_error (&error);

  i = interest_from_json ("{ node.name = \"~(alsa\" }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVARIANT);
  g_assert_null (i);
  g_clear_error (&error);
}

static WpObjectInterest *
interest_from_json_core (WpCore * core, const gchar * str, GError ** error)
{
  g_autoptr (WpSpaJson) json = wp_spa_json_new_from_string (str);
  return wp_json_utils_match_to_interest (json, core, error);
}

static void
test_match_to_interest_associated (void)
{
  g_autoptr (WpCore) core = wp_core_new (NULL, NULL, NULL);
  g_autoptr (WpObjectInterest) i = NULL;
  g_autoptr (GError) error = NULL;

  /* nested associations; their keys are global properties by default */
  i = interest_from_json_core (core, "{"
      "  @type = port"
      "  @associated.node.id = {"
      "    @type = node"
      "    @associated.client.id = { @type = client, pipewire.access = flatpak }"
      "  }"
      "  @referenced.link.input.port = { @type = link }"
      "}", &error);
  g_assert_no_error (error);
  g_assert_nonnull (i);
  g_clear_pointer (&i, wp_object_interest_unref);

  /* the other globals are only checked on their global properties */
  i = interest_from_json_core (core,
      "{ @associated.client.id = { @pw.application.name = paplay } }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVARIANT);
  g_assert_null (i);
  g_clear_error (&error);

  i = interest_from_json_core (core,
      "{ @associated.client.id = { @type = properties, a = b } }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVARIANT);
  g_assert_null (i);
  g_clear_error (&error);

  i = interest_from_json_core (core, "{ @associated.client.id = 3 }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT);
  g_assert_null (i);
  g_clear_error (&error);

  /* associations need a core */
  i = interest_from_json_core (NULL,
      "{ @associated.client.id = { pipewire.access = flatpak } }", &error);
  g_assert_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT);
  g_assert_null (i);
  g_clear_error (&error);
}

gint
main (gint argc, gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);
  wp_init (WP_INIT_ALL);

  g_test_add_func ("/wp/json-utils/match_rules_update_props",
      test_match_rules_update_properties);
  g_test_add_func ("/wp/json-utils/match_rules", test_match_rules);
  g_test_add_func ("/wp/json-utils/match_to_interest",
      test_match_to_interest);
  g_test_add_func ("/wp/json-utils/match_to_interest_associated",
      test_match_to_interest_associated);

  return g_test_run ();
}
