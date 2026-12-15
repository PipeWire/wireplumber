/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_RULES_H__
#define __WIREPLUMBER_RULES_H__

#include "core.h"
#include "json-utils.h"

G_BEGIN_DECLS

/*!
 * \brief The WpRules GType
 * \ingroup wprules
 * \since 0.6.0
 */
#define WP_TYPE_RULES (wp_rules_get_type ())
WP_API
G_DECLARE_FINAL_TYPE (WpRules, wp_rules, WP, RULES, GObject)

WP_API
WpRules * wp_rules_new (WpCore * core);

WP_API
WpCore * wp_rules_get_core (WpRules * self);

WP_API
guint32 wp_rules_add_rule (WpRules * self, WpObjectInterest * matches,
    WpSpaJson * actions);

WP_API
guint32 wp_rules_add_json_rule (WpRules * self, WpSpaJson * json_rule);

WP_API
void wp_rules_remove_rule (WpRules * self, guint32 rule_id);

WP_API
gboolean wp_rules_match_properties (WpRules * self, WpProperties * props,
    WpRuleMatchCallback callback, gpointer data, GError ** error);

WP_API
gboolean wp_rules_match_object (WpRules * self, gpointer object,
    WpProperties * extra_props, WpRuleMatchCallback callback, gpointer data,
    GError ** error);

WP_API
WpProperties * wp_rules_get_updated_properties (WpRules * self,
    WpProperties * props);

WP_API
WpProperties * wp_rules_get_updated_object_properties (WpRules * self,
    gpointer object, WpProperties * extra_props);

G_END_DECLS

#endif
