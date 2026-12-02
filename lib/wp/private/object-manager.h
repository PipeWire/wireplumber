/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_PRIVATE_OBJECT_MANAGER_H__
#define __WIREPLUMBER_PRIVATE_OBJECT_MANAGER_H__

#include "../object-manager.h"

G_BEGIN_DECLS

typedef struct _WpGlobal WpGlobal;

void wp_object_manager_maybe_objects_changed (WpObjectManager * self);

void wp_object_manager_add_object (WpObjectManager * self, gpointer object);

void wp_object_manager_rm_object (WpObjectManager * self, gpointer object);

void wp_object_manager_add_global (WpObjectManager * self, WpGlobal * global);

G_END_DECLS

#endif
