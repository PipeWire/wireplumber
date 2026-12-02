/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_PRIVATE_EVENT_HOOK_H__
#define __WIREPLUMBER_PRIVATE_EVENT_HOOK_H__

#include "../event-hook.h"

G_BEGIN_DECLS

WpEventDispatcher * wp_event_hook_get_dispatcher (WpEventHook * self);

void wp_event_hook_set_dispatcher (WpEventHook * self,
    WpEventDispatcher * dispatcher);

G_END_DECLS

#endif
