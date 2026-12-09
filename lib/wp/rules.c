/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "rules.h"
#include "json-utils.h"
#include "core.h"
#include "log.h"
#include "stream.h"
#include "proxy-interfaces.h"

#include <spa/utils/defs.h>

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-rules")

/*! \defgroup wprules Rules */
/*!
 * \struct WpRules
 *
 * WpRules holds JSON rules, in the format accepted by
 * wp_json_utils_match_rules(), with their matches already converted to object
 * interests. This avoids parsing the rules as JSON every time some properties
 * are matched against them.
 *
 * \gproperties
 *
 * \gproperty{core, WpCore *, G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY,
 *   The core\, used to look up the associated globals}
 */

typedef struct {
  guint32 id;
  GPtrArray *interests;
  WpSpaJson *actions;
} Rule;

static void
rule_free (Rule * self)
{
  g_clear_pointer (&self->interests, g_ptr_array_unref);
  g_clear_pointer (&self->actions, wp_spa_json_unref);
  g_free (self);
}

struct _WpRules {
  GObject parent;
  GWeakRef core;
  GPtrArray *rules;
  guint32 next_rule_id;
};

enum {
  PROP_0,
  PROP_CORE,
};

G_DEFINE_TYPE (WpRules, wp_rules, G_TYPE_OBJECT)

static void
wp_rules_init (WpRules * self)
{
  g_weak_ref_init (&self->core, NULL);
  self->rules = g_ptr_array_new_with_free_func ((GDestroyNotify) rule_free);
}

static void
wp_rules_finalize (GObject * object)
{
  WpRules *self = WP_RULES (object);

  g_clear_pointer (&self->rules, g_ptr_array_unref);
  g_weak_ref_clear (&self->core);

  G_OBJECT_CLASS (wp_rules_parent_class)->finalize (object);
}

static void
wp_rules_get_property (GObject * object, guint property_id, GValue * value,
    GParamSpec * pspec)
{
  WpRules *self = WP_RULES (object);

  switch (property_id) {
  case PROP_CORE:
    g_value_take_object (value, g_weak_ref_get (&self->core));
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_rules_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpRules *self = WP_RULES (object);

  switch (property_id) {
  case PROP_CORE:
    g_weak_ref_set (&self->core, g_value_get_object (value));
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_rules_class_init (WpRulesClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;

  object_class->finalize = wp_rules_finalize;
  object_class->get_property = wp_rules_get_property;
  object_class->set_property = wp_rules_set_property;

  g_object_class_install_property (object_class, PROP_CORE,
      g_param_spec_object ("core", "core", "The core", WP_TYPE_CORE,
          G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));
}

static Rule *
parse_rule (WpSpaJson * json, WpCore * core)
{
  g_autoptr (WpSpaJson) matches = NULL;
  g_autoptr (WpSpaJson) actions = NULL;
  g_autoptr (WpIterator) it = NULL;
  g_auto (GValue) item = G_VALUE_INIT;
  Rule *rule;

  if (!wp_spa_json_is_object (json) ||
      !wp_spa_json_object_get (json,
          "matches", "J", &matches,
          "actions", "J", &actions,
          NULL) ||
      !wp_spa_json_is_array (matches) ||
      !wp_spa_json_is_object (actions)) {
    wp_warning ("skipping malformed rule: it needs a 'matches' array and an "
        "'actions' object");
    return NULL;
  }

  rule = g_new0 (Rule, 1);
  rule->interests = g_ptr_array_new_with_free_func (
      (GDestroyNotify) wp_object_interest_unref);
  rule->actions = g_steal_pointer (&actions);

  /* like in JSON rules, a malformed match object just never matches */
  it = wp_spa_json_new_iterator (matches);
  for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
    g_autoptr (GError) error = NULL;
    WpObjectInterest *interest = wp_json_utils_match_to_interest (
        g_value_get_boxed (&item), core, &error);
    if (!interest) {
      wp_warning ("skipping malformed rule match: %s", error->message);
      continue;
    }
    g_ptr_array_add (rule->interests, interest);
  }

  return rule;
}

/*!
 * \brief Creates a new, empty, WpRules object.
 *
 * \ingroup wprules
 * \param core (nullable): the core, used to look up the associated globals
 * \returns (transfer full): the new rules
 * \since 0.6.0
 */
WpRules *
wp_rules_new (WpCore * core)
{
  g_return_val_if_fail (!core || WP_IS_CORE (core), NULL);

  return g_object_new (WP_TYPE_RULES, "core", core, NULL);
}

/*!
 * \brief Gets the core of the rules.
 *
 * \ingroup wprules
 * \param self the rules
 * \returns (transfer full)(nullable): the core of the rules, or NULL if they
 *   have none
 * \since 0.6.0
 */
WpCore *
wp_rules_get_core (WpRules * self)
{
  g_return_val_if_fail (WP_IS_RULES (self), NULL);

  return g_weak_ref_get (&self->core);
}

static guint32
add_rule (WpRules * self, Rule * rule)
{
  rule->id = self->next_rule_id++;
  if (self->next_rule_id == SPA_ID_INVALID)
    self->next_rule_id = 0;
  g_ptr_array_add (self->rules, rule);
  return rule->id;
}

/*!
 * \brief Adds a rule from an object interest and its actions.
 *
 * The \a actions are performed on the properties or objects that satisfy the
 * \a matches interest.
 *
 * \ingroup wprules
 * \param self the rules
 * \param matches (transfer none): the interest of the rule
 * \param actions (transfer none): the actions of the rule, as a JSON object
 * \returns the added rule ID, or SPA_ID_INVALID on error
 * \since 0.6.0
 */
guint32
wp_rules_add_rule (WpRules * self, WpObjectInterest * matches,
    WpSpaJson * actions)
{
  Rule *rule;

  g_return_val_if_fail (WP_IS_RULES (self), SPA_ID_INVALID);
  g_return_val_if_fail (matches, SPA_ID_INVALID);
  g_return_val_if_fail (actions && wp_spa_json_is_object (actions),
      SPA_ID_INVALID);

  if (!wp_object_interest_validate (matches, NULL))
    return SPA_ID_INVALID;

  rule = g_new0 (Rule, 1);
  rule->interests = g_ptr_array_new_with_free_func (
      (GDestroyNotify) wp_object_interest_unref);
  g_ptr_array_add (rule->interests, wp_object_interest_ref (matches));
  rule->actions = wp_spa_json_ref (actions);
  return add_rule (self, rule);
}

/*!
 * \brief Adds a rule from a JSON object.
 *
 * The JSON object must have "matches" and "actions" properties.
 *
 * \ingroup wprules
 * \param self the rules
 * \param json_rule (transfer none): the JSON object of the rule
 * \returns the added rule ID, or SPA_ID_INVALID if the rule is malformed
 * \since 0.6.0
 */
guint32
wp_rules_add_json_rule (WpRules * self, WpSpaJson * json_rule)
{
  g_autoptr (WpCore) core = NULL;
  Rule *rule;

  g_return_val_if_fail (WP_IS_RULES (self), SPA_ID_INVALID);
  g_return_val_if_fail (json_rule, SPA_ID_INVALID);

  core = g_weak_ref_get (&self->core);
  rule = parse_rule (json_rule, core);
  return rule ? add_rule (self, rule) : SPA_ID_INVALID;
}

/*!
 * \brief Removes a previously added rule.
 *
 * \ingroup wprules
 * \param self the rules
 * \param rule_id the rule ID returned by wp_rules_add_rule() or
 *   wp_rules_add_json_rule()
 * \since 0.6.0
 */
void
wp_rules_remove_rule (WpRules * self, guint32 rule_id)
{
  g_return_if_fail (WP_IS_RULES (self));
  g_return_if_fail (rule_id != SPA_ID_INVALID);

  for (guint i = 0; i < self->rules->len; i++) {
    Rule *rule = g_ptr_array_index (self->rules, i);
    if (rule->id == rule_id) {
      g_ptr_array_remove_index (self->rules, i);
      return;
    }
  }
}

static gboolean
interest_matches (WpObjectInterest * interest, GObject * object,
    WpProperties * props)
{
  /* without an object, there are no PipeWire and global properties; with an
   * object, those are the real ones of the object */
  if (!object)
    return wp_object_interest_matches_full (interest, 0, WP_TYPE_PROPERTIES,
        NULL, props, NULL, NULL) == WP_INTEREST_MATCH_ALL;

  return wp_object_interest_matches_full (interest, 0, G_OBJECT_TYPE (object),
      object, props, NULL, NULL) == WP_INTEREST_MATCH_ALL;
}

static gboolean
rule_matches (Rule * rule, GObject * object, WpProperties * props)
{
  for (guint i = 0; i < rule->interests->len; i++) {
    if (interest_matches (g_ptr_array_index (rule->interests, i), object,
            props))
      return TRUE;
  }
  return FALSE;
}

static gboolean
rules_match (WpRules * self, GObject * object, WpProperties * props,
    WpRuleMatchCallback callback, gpointer data, GError ** error)
{
  for (guint i = 0; i < self->rules->len; i++) {
    Rule *rule = g_ptr_array_index (self->rules, i);
    g_autoptr (WpIterator) it = NULL;
    g_auto (GValue) item = G_VALUE_INIT;

    if (!rule_matches (rule, object, props))
      continue;

    it = wp_spa_json_new_iterator (rule->actions);
    for (; wp_iterator_next (it, &item); g_value_unset (&item)) {
      g_auto (GValue) value = G_VALUE_INIT;
      g_autofree gchar *action =
          wp_spa_json_parse_string (g_value_get_boxed (&item));

      if (!wp_iterator_next (it, &value))
        break;
      if (!callback (data, action, g_value_get_boxed (&value), error))
        return FALSE;
    }
  }

  return TRUE;
}

/* a copy of the properties of a stream or a PipeWire object, if any, with the
 * extra properties on top of them */
static WpProperties *
object_properties_new (GObject * object, WpProperties * extra_props)
{
  g_autoptr (WpProperties) props = NULL;
  WpProperties *res;

  if (WP_IS_STREAM (object))
    props = wp_stream_get_properties (WP_STREAM (object));
  else if (WP_IS_PIPEWIRE_OBJECT (object))
    props = wp_pipewire_object_get_properties (WP_PIPEWIRE_OBJECT (object));

  res = props ? wp_properties_copy (props) : wp_properties_new_empty ();
  if (extra_props)
    wp_properties_update (res, extra_props);
  return res;
}

static gboolean
update_props_cb (gpointer data, const gchar * action, WpSpaJson * value,
    GError ** error)
{
  if (g_str_equal (action, "update-props"))
    wp_properties_update_from_json (data, value);
  return TRUE;
}

/*!
 * \brief Matches the given properties against the rules and calls the given
 * callback to perform actions on a successful match.
 *
 * The rules are checked in order, and the properties changed by a rule are
 * used to match the next ones.
 *
 * \ingroup wprules
 * \param self the rules
 * \param props (transfer none): the properties to match against the rules
 * \param callback (scope call)(closure data): a function to call for each
 *   action on a successful match
 * \param data data to be passed to \a callback
 * \param error (out)(optional): the error that occurred, if any
 * \returns FALSE if an error occurred, TRUE otherwise
 * \since 0.6.0
 */
gboolean
wp_rules_match_properties (WpRules * self, WpProperties * props,
    WpRuleMatchCallback callback, gpointer data, GError ** error)
{
  g_return_val_if_fail (WP_IS_RULES (self), FALSE);
  g_return_val_if_fail (props, FALSE);
  g_return_val_if_fail (callback, FALSE);

  return rules_match (self, NULL, props, callback, data, error);
}

/*!
 * \brief Matches the given object against the rules and calls the given
 * callback to perform actions on a successful match.
 *
 * Like wp_rules_match_properties(), but matches the properties of \a object,
 * with \a extra_props on top of them if given.
 *
 * \ingroup wprules
 * \param self the rules
 * \param object (type GObject)(transfer none): the object to match
 * \param extra_props (transfer none)(nullable): properties to add to the ones
 *   of \a object, e.g. ones computed by the caller
 * \param callback (scope call)(closure data): a function to call for each
 *   action on a successful match
 * \param data data to be passed to \a callback
 * \param error (out)(optional): the error that occurred, if any
 * \returns FALSE if an error occurred, TRUE otherwise
 * \since 0.6.0
 */
gboolean
wp_rules_match_object (WpRules * self, gpointer object,
    WpProperties * extra_props, WpRuleMatchCallback callback, gpointer data,
    GError ** error)
{
  g_autoptr (WpProperties) props = NULL;

  g_return_val_if_fail (WP_IS_RULES (self), FALSE);
  g_return_val_if_fail (G_IS_OBJECT (object), FALSE);
  g_return_val_if_fail (callback, FALSE);

  props = object_properties_new (object, extra_props);
  return rules_match (self, object, props, callback, data, error);
}

/*!
 * \brief Matches the given properties against the rules and returns them
 * updated with the "update-props" actions of the matching rules.
 *
 * Like wp_rules_match_properties(), but returns an updated copy of \a props
 * instead of calling a callback.
 *
 * \ingroup wprules
 * \param self the rules
 * \param props (transfer none): the properties to match against the rules
 * \returns (transfer full): a copy of \a props, updated with the
 *   "update-props" actions of the matching rules
 * \since 0.6.0
 */
WpProperties *
wp_rules_get_updated_properties (WpRules * self, WpProperties * props)
{
  WpProperties *res;

  g_return_val_if_fail (WP_IS_RULES (self), NULL);
  g_return_val_if_fail (props, NULL);

  res = wp_properties_copy (props);
  rules_match (self, NULL, res, update_props_cb, res, NULL);
  return res;
}

/*!
 * \brief Matches the given object against the rules and returns its
 * properties updated with the "update-props" actions of the matching rules.
 *
 * Like wp_rules_match_object(), but returns an updated copy of the properties
 * of \a object and \a extra_props instead of calling a callback.
 *
 * \ingroup wprules
 * \param self the rules
 * \param object (type GObject)(transfer none): the object to match
 * \param extra_props (transfer none)(nullable): properties to add to the ones
 *   of \a object, e.g. ones computed by the caller
 * \returns (transfer full): the updated copy of the properties
 * \since 0.6.0
 */
WpProperties *
wp_rules_get_updated_object_properties (WpRules * self, gpointer object,
    WpProperties * extra_props)
{
  WpProperties *res;

  g_return_val_if_fail (WP_IS_RULES (self), NULL);
  g_return_val_if_fail (G_IS_OBJECT (object), NULL);

  res = object_properties_new (object, extra_props);
  rules_match (self, object, res, update_props_cb, res, NULL);
  return res;
}
