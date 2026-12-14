/* WirePlumber
 *
 * Copyright © 2021 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_DEFAULT_STREAMS_H__
#define __WIREPLUMBER_DEFAULT_STREAMS_H__

#include "plugin.h"
#include "stream.h"

G_BEGIN_DECLS

/*!
 * \brief The WpDefaultStreams GType
 * \ingroup wpdefaultstreams
 * \since 0.6.0
 */
#define WP_TYPE_DEFAULT_STREAMS (wp_default_streams_get_type ())
WP_API
G_DECLARE_FINAL_TYPE (WpDefaultStreams, wp_default_streams, WP,
    DEFAULT_STREAMS, WpPlugin)

WP_API
WpStream * wp_default_streams_get_stream (
    WpDefaultStreams *self, const gchar *media_class);

WP_API
gboolean wp_default_streams_get_configured_stream (WpDefaultStreams *self,
    const gchar *media_class, const gchar **node_name,
    const gchar **stream_name);

WP_API
gboolean wp_default_streams_set_configured_stream (
    WpDefaultStreams *self, const gchar *media_class,
    const gchar *node_name, const gchar *stream_name);

G_END_DECLS

#endif
