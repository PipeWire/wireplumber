/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_PRIVATE_PLUGIN_H__
#define __WIREPLUMBER_PRIVATE_PLUGIN_H__

#include "../plugin.h"

G_BEGIN_DECLS

/* Plugin Factory */

WpPlugin * wp_plugin_builtin_factory_make (WpCore * core,
    const gchar * factory_name, WpSpaJson * args, GError ** error);

void wp_plugin_register_builtin_factories (void);

G_END_DECLS

#endif
