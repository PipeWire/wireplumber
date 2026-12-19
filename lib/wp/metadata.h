/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author Raghavendra Rao <raghavendra.rao@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_METADATA_H__
#define __WIREPLUMBER_METADATA_H__

#include "global-proxy.h"

G_BEGIN_DECLS

/*!
 * \brief The WpMetadataItem GType
 * \ingroup wpmetadata
 */
#define WP_TYPE_METADATA_ITEM (wp_metadata_item_get_type ())
WP_API
GType wp_metadata_item_get_type (void);

typedef struct _WpMetadataItem WpMetadataItem;

WP_API
WpMetadataItem *wp_metadata_item_ref (WpMetadataItem *self);

WP_API
void wp_metadata_item_unref (WpMetadataItem *self);

WP_API
guint32 wp_metadata_item_get_subject (WpMetadataItem * self);

WP_API
const gchar * wp_metadata_item_get_key (WpMetadataItem * self);

WP_API
const gchar * wp_metadata_item_get_value_type (WpMetadataItem * self);

WP_API
const gchar * wp_metadata_item_get_value (WpMetadataItem * self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (WpMetadataItem, wp_metadata_item_unref)

/*!
 * \brief An extension of WpProxyFeatures for WpMetadata objects
 * \ingroup wpmetadata
 */
typedef enum { /*< flags >*/
  /*! caches metadata locally */
  WP_METADATA_FEATURE_DATA = (WP_PROXY_FEATURE_CUSTOM_START << 0),
} WpMetadataFeatures;

/*!
 * \brief The WpMetadata GType
 * \ingroup wpmetadata
 */
#define WP_TYPE_METADATA (wp_metadata_get_type ())

WP_API
G_DECLARE_FINAL_TYPE (WpMetadata, wp_metadata, WP, METADATA, WpGlobalProxy)

WP_API
WpIterator * wp_metadata_new_iterator (WpMetadata * self, guint32 subject);

WP_API
const gchar * wp_metadata_find (WpMetadata * self, guint32 subject,
    const gchar * key, const gchar ** type);

WP_API
void wp_metadata_set (WpMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value,
    GCancellable * cancellable, GAsyncReadyCallback callback,
    gpointer user_data);

WP_API
void wp_metadata_set_closure (WpMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value,
    GCancellable * cancellable, GClosure * closure);

WP_API
void wp_metadata_clear (WpMetadata * self, GCancellable * cancellable,
    GAsyncReadyCallback callback, gpointer user_data);

WP_API
void wp_metadata_clear_closure (WpMetadata * self, GCancellable * cancellable,
    GClosure * closure);

WP_API
gboolean wp_metadata_change_finish (WpMetadata * self, GAsyncResult * res,
    GError ** error);

/*!
 * \brief The WpImplMetadata GType
 * \ingroup wpmetadata
 */
#define WP_TYPE_IMPL_METADATA (wp_impl_metadata_get_type ())

WP_API
G_DECLARE_FINAL_TYPE (WpImplMetadata, wp_impl_metadata, WP, IMPL_METADATA, WpProxy)

WP_API
WpImplMetadata * wp_impl_metadata_new (WpCore * core);

WP_API
WpImplMetadata * wp_impl_metadata_new_full (WpCore * core, const gchar *name,
    WpProperties *properties);

WP_API
void wp_impl_metadata_set (WpImplMetadata * self, guint32 subject,
    const gchar * key, const gchar * type, const gchar * value);

WP_API
void wp_impl_metadata_clear (WpImplMetadata * self);

WP_API
const gchar * wp_impl_metadata_find (WpImplMetadata * self, guint32 subject,
    const gchar * key, const gchar ** type);

WP_API
WpIterator * wp_impl_metadata_new_iterator (WpImplMetadata * self,
    guint32 subject);

G_END_DECLS

#endif
