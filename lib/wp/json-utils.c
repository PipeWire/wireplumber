/* WirePlumber
 *
 * Copyright © 2023 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "json-utils.h"
#include "object-interest.h"
#include "object.h"
#include "global-proxy.h"
#include "core.h"
#include "error.h"
#include "log.h"

#include <pipewire/pipewire.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-json-utils")

/*! \defgroup wpjsonutils Json Utilities */

struct match_rules_cb_data
{
  WpRuleMatchCallback callback;
  gpointer data;
  GError **error;
};

static int
match_rules_cb (void *data, const char *location, const char *action,
    const char *str, size_t len)
{
  struct match_rules_cb_data *cb_data = data;
  g_autoptr (WpSpaJson) json = wp_spa_json_new_wrap_stringn (str, len);
  return cb_data->callback (cb_data->data, action, json, cb_data->error) ? 0 : -EPIPE;
}

/*!
 * \brief Matches the given properties against a set of rules described in JSON
 * and calls the given callback to perform actions on a successful match.
 *
 * The given JSON should be an array of objects, where each object has a
 * "matches" and an "actions" property. The "matches" value should also be
 * an array of objects, where each object is a set of properties to match.
 * Inside such an object, all properties must match to consider a successful
 * match. However, if multiple objects are provided, only one object needs
 * to match.
 *
 * The "actions" value should be an object where the key is the action name
 * and the value can be any valid JSON. Both the action name and the value are
 * passed as-is on the \a callback.
 *
 * \verbatim
 * [
 *     {
 *         matches = [
 *             # any of the items in matches needs to match, if one does,
 *             # actions are emitted.
 *             {
 *                 # all keys must match the value. ! negates. ~ starts regex.
 *                 <key> = <value>
 *                 ...
 *             }
 *             ...
 *         ]
 *         actions = {
 *             <action> = <value>
 *             ...
 *         }
 *     }
 * ]
 * \endverbatim
 *
 * \ingroup wpjsonutils
 * \param json a JSON array containing rules in the described format
 * \param match_props (transfer none): the properties to match against the rules
 * \param callback (scope call)(closure data): a function to call for each action on a successful match
 * \param data data to be passed to \a callback
 * \param error (out)(optional): the error that occurred, if any
 * \returns FALSE if an error occurred, TRUE otherwise
 */
gboolean
wp_json_utils_match_rules (WpSpaJson *json, WpProperties *match_props,
    WpRuleMatchCallback callback, gpointer data, GError ** error)
{
  g_autoptr (GError) cb_error = NULL;
  struct match_rules_cb_data cb_data = { callback, data, &cb_error };

  int res = pw_conf_match_rules (wp_spa_json_get_data (json),
      wp_spa_json_get_size (json), NULL, wp_properties_peek_dict (match_props),
      match_rules_cb, &cb_data);

  if (res < 0) {
    if (cb_error)
      g_propagate_error (error, g_steal_pointer (&cb_error));
    else
      g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_OPERATION_FAILED,
          "match rules error: %s", spa_strerror (res));
    return FALSE;
  }

  return TRUE;
}

struct update_props_cb_data
{
  WpProperties *props;
  gint count;
};

static gboolean
update_props_cb (gpointer data, const gchar * action, WpSpaJson * value,
    GError ** error)
{
  struct update_props_cb_data *cb_data = data;
  if (g_str_equal (action, "update-props"))
    cb_data->count += wp_properties_update_from_json (cb_data->props, value);
  return TRUE;
}

/*!
 * \brief Matches the given properties against a set of rules described in JSON
 * and updates the properties if the rule actions include the "update-props"
 * action.
 *
 * \ingroup wpjsonutils
 * \param json a JSON array containing rules in the format accepted by
 *    wp_json_utils_match_rules()
 * \param props (transfer none): the properties to match against the rules
 *    and also update, acting on the "update-props" action
 * \returns the number of properties that were updated
 */
gint
wp_json_utils_match_rules_update_properties (WpSpaJson *json, WpProperties *props)
{
  g_autoptr (GError) cb_error = NULL;
  struct update_props_cb_data cb_data = { props, 0 };

  wp_json_utils_match_rules (json, props, update_props_cb, &cb_data, &cb_error);
  if (cb_error)
    wp_notice ("%s", cb_error->message);

  return cb_data.count;
}


#define OVERRIDE_SECTION_PREFIX "override."

static WpSpaJson *
merge_json_objects (WpSpaJson *a, WpSpaJson *b)
{
  g_autoptr (WpSpaJsonBuilder) builder = NULL;

  builder = wp_spa_json_builder_new_object ();

  /* Add all properties from 'a' that don't exist in 'b' */
  {
    g_autoptr (WpIterator) it = wp_spa_json_new_iterator (a);
    g_auto (GValue) item = G_VALUE_INIT;
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      g_autoptr (WpSpaJson) key = NULL;
      g_autoptr (WpSpaJson) val = NULL;
      g_autoptr (WpSpaJson) j = NULL;
      g_autofree gchar *str = NULL;
      const gchar *key_str;
      g_autofree gchar *override_key_str = NULL;
      gboolean override;

      key = g_value_dup_boxed (&item);
      key_str = str = wp_spa_json_parse_string (key);
      g_return_val_if_fail (key_str, NULL);
      override = g_str_has_prefix (str, OVERRIDE_SECTION_PREFIX);
      if (override)
        key_str += strlen (OVERRIDE_SECTION_PREFIX);
      override_key_str = g_strdup_printf (OVERRIDE_SECTION_PREFIX "%s", key_str);

      g_value_unset (&item);
      g_return_val_if_fail (wp_iterator_next (it, &item), NULL);
      val = g_value_dup_boxed (&item);

      if (!wp_spa_json_object_get (b, key_str, "J", &j, NULL) &&
          !wp_spa_json_object_get (b, override_key_str, "J", &j, NULL)) {
        wp_spa_json_builder_add_property (builder, key_str);
        wp_spa_json_builder_add_json (builder, val);
      }
    }
  }

  /* Add properties from 'b' that don't exist in 'a'. If a property
   * exists in 'a' and does not have the 'override.' prefix, recursively
   * merge it before adding it. Otherwise override it. */
  {
    g_autoptr (WpIterator) it = wp_spa_json_new_iterator (b);
    g_auto (GValue) item = G_VALUE_INIT;
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      g_autoptr (WpSpaJson) key = NULL;
      g_autoptr (WpSpaJson) val = NULL;
      g_autoptr (WpSpaJson) j = NULL;
      g_autofree gchar *str = NULL;
      const gchar *key_str;
      g_autofree gchar *override_key_str = NULL;
      gboolean override;

      key = g_value_dup_boxed (&item);
      key_str = str = wp_spa_json_parse_string (key);
      g_return_val_if_fail (key_str, NULL);
      override = g_str_has_prefix (str, OVERRIDE_SECTION_PREFIX);
      if (override)
        key_str += strlen (OVERRIDE_SECTION_PREFIX);
      override_key_str = g_strdup_printf (OVERRIDE_SECTION_PREFIX "%s", key_str);

      g_value_unset (&item);
      g_return_val_if_fail (wp_iterator_next (it, &item), NULL);
      val = g_value_dup_boxed (&item);

      if (!override && wp_spa_json_is_container (val) &&
          (wp_spa_json_object_get (a, key_str, "J", &j, NULL) ||
           wp_spa_json_object_get (a, override_key_str, "J", &j, NULL))) {
        g_autoptr (WpSpaJson) merged = wp_json_utils_merge_containers (j, val);
        if (!merged) {
          wp_warning ("skipping merge of %s as JSON values are not compatible containers",
              key_str);
          continue;
        }
        wp_spa_json_builder_add_property (builder, key_str);
        wp_spa_json_builder_add_json (builder, merged);
      } else {
        wp_spa_json_builder_add_property (builder, key_str);
        wp_spa_json_builder_add_json (builder, val);
      }
    }
  }

  return wp_spa_json_builder_end (builder);
}

static WpSpaJson *
merge_json_arrays (WpSpaJson * a, WpSpaJson * b)
{
  g_autoptr (WpSpaJsonBuilder) builder = NULL;

  builder = wp_spa_json_builder_new_array ();

  /* Add all elements from 'a' */
  {
    g_autoptr (WpIterator) it = wp_spa_json_new_iterator (a);
    g_auto (GValue) item = G_VALUE_INIT;
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      WpSpaJson *j = g_value_get_boxed (&item);
      wp_spa_json_builder_add_json (builder, j);
    }
  }

  /* Add all elements from 'b' */
  {
    g_autoptr (WpIterator) it = wp_spa_json_new_iterator (b);
    g_auto (GValue) item = G_VALUE_INIT;
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      WpSpaJson *j = g_value_get_boxed (&item);
      wp_spa_json_builder_add_json (builder, j);
    }
  }

  return wp_spa_json_builder_end (builder);
}

/*!
 * \brief Merges two JSON containers (objects or arrays) into one.
 *
 * If both \a a and \a b are objects, the result will be a new object
 * containing all properties from both \a a and \a b. If a property exists
 * in both \a a and \a b, the values are recursively merged. If a property
 * exists in both \a a and \a b and the property name starts with the
 * "override." prefix in either of those, the value from the key with the
 * prefix is used.
 *
 * If both \a a and \a b are arrays, the result will be a new array
 * containing all elements from both \a a and \a b.
 *
 * If \a a and \a b are not of the same type, NULL is returned.
 *
 * \ingroup wpjsonutils
 * \param a (transfer none): a JSON container
 * \param b (transfer none): a JSON container
 * \returns a new JSON container containing the merged contents of \a a and \a b
 *    or NULL if \a a and \a b are not of the same type
 */
WpSpaJson *
wp_json_utils_merge_containers (WpSpaJson * a, WpSpaJson * b)
{
  if (wp_spa_json_is_array (a) && wp_spa_json_is_array (b))
    return merge_json_arrays (a, b);
  else if (wp_spa_json_is_object (a) && wp_spa_json_is_object (b))
    return merge_json_objects (a, b);
  return NULL;
}

static GType
json_match_parse_gtype (const gchar * str)
{
  g_autofree gchar *typestr = NULL;
  GType res;

  /* "node" -> "WpNode", otherwise the type name as is */
  typestr = g_strdup_printf ("Wp%s", str);
  typestr[2] = g_ascii_toupper (typestr[2]);
  res = g_type_from_name (typestr);
  return res != G_TYPE_INVALID ? res : g_type_from_name (str);
}

static gboolean
json_match_add_constraint (WpObjectInterest * interest, const gchar * key,
    WpSpaJson * value, GError ** error)
{
  WpConstraintType type = WP_CONSTRAINT_TYPE_WP_PROPERTY;
  const gchar *subject = key;
  g_autofree gchar *str = NULL;
  g_autofree gchar *val = NULL;
  gboolean parse_string = TRUE, negate = FALSE, regex = FALSE;
  const gchar *rest;
  gint len;
  GVariant *variant;

  /* parse the value and its modifiers like pw_conf_find_match() does */
  if (wp_spa_json_is_string (value)) {
    str = wp_spa_json_parse_string (value);
    parse_string = FALSE;
  } else {
    str = g_strndup (wp_spa_json_get_data (value),
        wp_spa_json_get_size (value));
  }

  if (key[0] == '@') {
    if (g_str_has_prefix (key, "@gobject.")) {
      type = WP_CONSTRAINT_TYPE_G_PROPERTY;
      subject = key + strlen ("@gobject.");
    } else if (g_str_has_prefix (key, "@pw-global.")) {
      type = WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY;
      subject = key + strlen ("@pw-global.");
    } else if (g_str_has_prefix (key, "@pw.")) {
      type = WP_CONSTRAINT_TYPE_PW_PROPERTY;
      subject = key + strlen ("@pw.");
    } else if (g_str_has_prefix (key, "@wp.")) {
      type = WP_CONSTRAINT_TYPE_WP_PROPERTY;
      subject = key + strlen ("@wp.");
    } else {
      g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
          "unknown special key '%s'", key);
      return FALSE;
    }
  }

  rest = str;
  if (*rest == '!') {
    negate = TRUE;
    parse_string = TRUE;
    rest++;
  }
  if (*rest == '~') {
    regex = TRUE;
    parse_string = TRUE;
    rest++;
  }
  len = strlen (rest);

  /* an unquoted null checks for absence, !null for presence */
  if (parse_string && spa_json_is_null (rest, len)) {
    wp_object_interest_add_constraint (interest, type, subject,
        negate ? WP_CONSTRAINT_VERB_IS_PRESENT : WP_CONSTRAINT_VERB_IS_ABSENT,
        NULL);
    return TRUE;
  }

  /* unescape again after a modifier */
  val = g_malloc (len + 1);
  if (spa_json_parse_stringn (rest, len, val, len + 1) < 0) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "invalid string '%s' in key '%s'", rest, key);
    return FALSE;
  }

  /* GObject properties are typed, unlike PipeWire properties */
  if (type == WP_CONSTRAINT_TYPE_G_PROPERTY && !regex && parse_string &&
      !spa_json_is_string (rest, len)) {
    bool b;
    if (spa_json_parse_bool (rest, len, &b) > 0)
      variant = g_variant_new_boolean (b);
    else if (spa_json_is_int (rest, len))
      variant = g_variant_new_int64 (g_ascii_strtoll (val, NULL, 10));
    else if (spa_json_is_float (rest, len))
      variant = g_variant_new_double (g_ascii_strtod (val, NULL));
    else
      variant = g_variant_new_string (val);
  } else {
    variant = g_variant_new_string (val);
  }

  if (regex)
    wp_object_interest_add_constraint (interest, type, subject,
        negate ? WP_CONSTRAINT_VERB_NOT_REGEX : WP_CONSTRAINT_VERB_REGEX,
        variant);
  else
    wp_object_interest_add_constraint (interest, type, subject,
        negate ? WP_CONSTRAINT_VERB_NOT_EQUALS : WP_CONSTRAINT_VERB_EQUALS,
        variant);
  return TRUE;
}

static WpObjectInterest *
json_match_to_interest (WpSpaJson * json, WpCore * core, gboolean nested,
    GError ** error);

static gboolean
json_match_add_association (WpObjectInterest * interest, WpCore * core,
    const gchar * key, WpSpaJson * value, GError ** error)
{
  gboolean referenced = g_str_has_prefix (key, "@referenced.");
  const gchar *subject = strchr (key, '.') + 1;
  WpObjectInterest *other;

  other = json_match_to_interest (value, core, TRUE, error);
  if (!other)
    return FALSE;

  if (!(referenced ? wp_object_interest_add_referenced :
          wp_object_interest_add_associated) (interest, subject, other)) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "key '%s' is not allowed here", key);
    return FALSE;
  }
  return TRUE;
}

static WpObjectInterest *
json_match_to_interest (WpSpaJson * json, WpCore * core, gboolean nested,
    GError ** error)
{
  g_autoptr (WpObjectInterest) interest = NULL;
  g_autoptr (WpIterator) it = NULL;
  g_autoptr (WpSpaJson) type_json = NULL;
  g_auto (GValue) item = G_VALUE_INIT;
  /* associations can only be made with globals */
  GType gtype = nested ? WP_TYPE_GLOBAL_PROXY : G_TYPE_NONE;
  gboolean empty = TRUE;

  if (!wp_spa_json_is_object (json)) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "JSON match must be an object");
    return NULL;
  }

  if (wp_spa_json_object_get (json, "@type", "J", &type_json, NULL)) {
    g_autofree gchar *type_str = wp_spa_json_parse_string (type_json);
    gtype = json_match_parse_gtype (type_str);
    if (gtype == G_TYPE_INVALID) {
      g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
          "unknown @type '%s'", type_str);
      return NULL;
    }
  }

  interest = wp_object_interest_new_type (core, gtype);
  it = wp_spa_json_new_iterator (json);

  for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
    g_auto (GValue) value_item = G_VALUE_INIT;
    g_autofree gchar *key =
        wp_spa_json_parse_string (g_value_get_boxed (&item));
    WpSpaJson *value;

    if (!wp_iterator_next (it, &value_item)) {
      g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
          "key '%s' has no value", key);
      return NULL;
    }
    value = g_value_get_boxed (&value_item);
    empty = FALSE;

    if (g_str_equal (key, "@type"))
      continue;

    if (g_str_has_prefix (key, "@associated.") ||
        g_str_has_prefix (key, "@referenced.")) {
      if (!json_match_add_association (interest, core, key, value, error))
        return NULL;
    } else if (!json_match_add_constraint (interest, key, value, error)) {
      return NULL;
    }
  }

  if (empty) {
    g_set_error (error, WP_DOMAIN_LIBRARY, WP_LIBRARY_ERROR_INVALID_ARGUMENT,
        "JSON match object is empty");
    return NULL;
  }

  return g_steal_pointer (&interest);
}

/*!
 * \brief Creates an object interest from a match object of a JSON rule.
 *
 * The \a json object is one of the objects of the "matches" array of a rule.
 * Since the objects of that array are OR'ed, an object matches the array if it
 * matches any of their interests. Values are interpreted like in
 * wp_json_utils_match_rules(): `!` negates, `~` starts a regular expression,
 * `null` matches when the property is absent and `!null` when it is present.
 * Empty objects never match in JSON rules, so they are rejected.
 *
 * Keys apply to the first of the WirePlumber, PipeWire and global properties
 * of the object that has them (WP_CONSTRAINT_TYPE_WP_PROPERTY) by default.
 * The following keys have a special meaning:
 *  - `@type`: the object type of the interest, either as a GType name or
 *    without the "Wp" prefix (e.g. "node" for WpNode). Without it, the
 *    interest matches objects of any type
 *  - `@gobject.` prefix: WP_CONSTRAINT_TYPE_G_PROPERTY constraint on the
 *    rest of the key
 *  - `@pw-global.` prefix: WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY constraint
 *  - `@pw.` prefix: WP_CONSTRAINT_TYPE_PW_PROPERTY constraint
 *  - `@%wp.` prefix: WP_CONSTRAINT_TYPE_WP_PROPERTY constraint, like keys
 *    without a prefix
 *  - `@associated.` prefix: the value is a match object that the global
 *    referred to by the rest of the key must match; see
 *    wp_object_interest_add_associated()
 *  - `@referenced.` prefix: the value is a match object that a global
 *    referring to the object with the rest of the key must match; see
 *    wp_object_interest_add_referenced()
 *  - any other key starting with `@` is an error
 *
 * The match objects of `@associated.` and `@referenced.` keys can have their
 * own associations. Since those globals are only checked on their global
 * properties, `@type` defaults to WpGlobalProxy and keys with a prefix other
 * than `@pw-global.` and `@%wp.` are not allowed.
 *
 * \code
 * {
 *   @type = port
 *   port.direction = in
 *   @associated.node.id = {
 *     @type = node
 *     @associated.client.id = { @type = client, pipewire.access = flatpak }
 *   }
 * }
 * \endcode
 *
 * \ingroup wpjsonutils
 * \param json a JSON object, as in the "matches" array of a rule
 * \param core (nullable): the core, used to look up the globals of
 *   `@associated.` and `@referenced.` keys, which are not allowed without it
 * \param error (out) (optional): the error, in case the conversion failed
 * \returns (transfer full) (nullable): the validated object interest, or NULL
 *   on error
 * \since 0.6.0
 */
WpObjectInterest *
wp_json_utils_match_to_interest (WpSpaJson * json, WpCore * core,
    GError ** error)
{
  g_autoptr (WpObjectInterest) interest = NULL;

  g_return_val_if_fail (json, NULL);
  g_return_val_if_fail (!core || WP_IS_CORE (core), NULL);

  interest = json_match_to_interest (json, core, FALSE, error);
  if (!interest || !wp_object_interest_validate (interest, error))
    return NULL;

  return g_steal_pointer (&interest);
}
