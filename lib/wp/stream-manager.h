/* WirePlumber
 *
 * Copyright © 2026 Collabora Ltd.
 *    @author Julian Bouzas <julian.bouzas@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_STREAM_MANAGER_H__
#define __WIREPLUMBER_STREAM_MANAGER_H__

#include "plugin.h"
#include "node.h"
#include "iterator.h"

G_BEGIN_DECLS

/*!
 * \brief The WpStreamManager GType
 * \ingroup wpstreammanager
 * \since 0.6.0
 */
#define WP_TYPE_STREAM_MANAGER (wp_stream_manager_get_type ())
WP_API
G_DECLARE_FINAL_TYPE (WpStreamManager, wp_stream_manager, WP, STREAM_MANAGER,
    WpPlugin)

WP_API
WpIterator * wp_stream_manager_new_node_streams_iterator (
    WpStreamManager * self, WpNode * node);

G_END_DECLS

#endif
