/* WirePlumber
 *
 * Copyright © 2020 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include "../common/base-test-fixture.h"
#include "../common/client-context-utils.h"

typedef struct {
  WpBaseTestFixture base;

  WpObjectManager *export_om;
  WpObjectManager *proxy_om;

  WpMetadata *global_metadata;
  WpMetadata *proxy_metadata;

  gint n_events;

} TestFixture;

static void
test_metadata_setup (TestFixture *self, gconstpointer user_data)
{
  wp_base_test_fixture_setup (&self->base, WP_BASE_TEST_FLAG_CLIENT_CORE);
  wp_test_client_context_load (&self->base);
  self->export_om = wp_object_manager_new (self->base.core);
  self->proxy_om = wp_object_manager_new (self->base.client_core);
}

static void
test_metadata_setup_no_client_context (TestFixture *self,
    gconstpointer user_data)
{
  wp_base_test_fixture_setup (&self->base, WP_BASE_TEST_FLAG_CLIENT_CORE);
  self->proxy_om = wp_object_manager_new (self->base.client_core);
}

static void
test_metadata_teardown (TestFixture *self, gconstpointer user_data)
{
  g_clear_object (&self->proxy_om);
  g_clear_object (&self->export_om);
  wp_base_test_fixture_teardown (&self->base);
}

static void
test_metadata_basic_exported_object_added (WpObjectManager *om,
    WpMetadata *metadata, TestFixture *fixture)
{
  g_debug ("exported object added");

  g_assert_true (WP_IS_METADATA (metadata));

  g_assert_null (fixture->global_metadata);
  fixture->global_metadata = WP_METADATA (metadata);

  if (++fixture->n_events == 3)
    g_main_loop_quit (fixture->base.loop);
}

static void
test_metadata_basic_exported_object_removed (WpObjectManager *om,
    WpMetadata *metadata, TestFixture *fixture)
{
  g_debug ("exported object removed");

  g_assert_true (WP_IS_METADATA (metadata));

  g_assert_nonnull (fixture->global_metadata);
  fixture->global_metadata = NULL;

  if (++fixture->n_events == 2)
    g_main_loop_quit (fixture->base.loop);
}

static void
test_metadata_basic_proxy_object_added (WpObjectManager *om,
    WpMetadata *metadata, TestFixture *fixture)
{
  g_debug ("proxy object added");

  g_assert_true (WP_IS_METADATA (metadata));

  g_assert_null (fixture->proxy_metadata);
  fixture->proxy_metadata = WP_METADATA (metadata);

  if (++fixture->n_events == 3)
    g_main_loop_quit (fixture->base.loop);
}

static void
test_metadata_basic_proxy_object_removed (WpObjectManager *om,
    WpMetadata *metadata, TestFixture *fixture)
{
  g_debug ("proxy object removed");

  g_assert_true (WP_IS_METADATA (metadata));

  g_assert_nonnull (fixture->proxy_metadata);
  fixture->proxy_metadata = NULL;

  if (++fixture->n_events == 2)
    g_main_loop_quit (fixture->base.loop);
}

static void
test_metadata_basic_export_done (WpObject * metadata, GAsyncResult * res,
    TestFixture *fixture)
{
  g_autoptr (GError) error = NULL;

  g_debug ("export done");

  g_assert_true (wp_object_activate_finish (metadata, res, &error));
  g_assert_no_error (error);

  g_assert_true (WP_IS_IMPL_METADATA (metadata));

  if (++fixture->n_events == 3)
    g_main_loop_quit (fixture->base.loop);
}

static void
test_metadata_basic_changed (WpMetadata *metadata, guint32 subject,
    const gchar *key, const gchar *type, const gchar *value,
    TestFixture *fixture)
{
  g_debug ("changed: %u %s", subject, key);

  g_assert_true (WP_IS_METADATA (metadata));
  g_assert_cmpuint (subject, !=, PW_ID_ANY);

  if (++fixture->n_events == 4)
    g_main_loop_quit (fixture->base.loop);
}

static void
test_metadata_set_done (WpMetadata *metadata, GAsyncResult *res,
    gboolean *done)
{
  g_autoptr (GError) error = NULL;
  g_assert_true (wp_metadata_change_finish (metadata, res, &error));
  g_assert_no_error (error);
  *done = TRUE;
}

static void
test_metadata_set_ok (WpMetadata *metadata, GAsyncResult *res, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_assert_true (wp_metadata_change_finish (metadata, res, &error));
  g_assert_no_error (error);
}

static void
test_metadata_set_failed (WpMetadata *metadata, GAsyncResult *res,
    gboolean *failed)
{
  g_autoptr (GError) error = NULL;
  g_assert_false (wp_metadata_change_finish (metadata, res, &error));
  g_assert_nonnull (error);
  *failed = TRUE;
}

static void
test_metadata_basic (TestFixture *fixture, gconstpointer data)
{
  g_autoptr (WpImplMetadata) impl = NULL;
  WpMetadata *metadata;

  /* set up the export side */
  g_signal_connect (fixture->export_om, "object_added",
      (GCallback) test_metadata_basic_exported_object_added, fixture);
  g_signal_connect (fixture->export_om, "object-removed",
      (GCallback) test_metadata_basic_exported_object_removed, fixture);
  wp_object_manager_add_interest (fixture->export_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s", "default",
      NULL);
  wp_object_manager_request_object_features (fixture->export_om,
      WP_TYPE_METADATA, WP_OBJECT_FEATURES_ALL);
  test_object_manager_install (fixture->export_om);

  /* set up the proxy side */
  g_signal_connect (fixture->proxy_om, "object_added",
      (GCallback) test_metadata_basic_proxy_object_added, fixture);
  g_signal_connect (fixture->proxy_om, "object-removed",
      (GCallback) test_metadata_basic_proxy_object_removed, fixture);
  wp_object_manager_add_interest (fixture->proxy_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s", "default",
      NULL);
  wp_object_manager_request_object_features (fixture->proxy_om,
      WP_TYPE_METADATA, WP_OBJECT_FEATURES_ALL);
  test_object_manager_install (fixture->proxy_om);

  /* create metadata */
  impl = wp_impl_metadata_new (fixture->base.core);

  /* do export and run until objects are created and features are cached */
  fixture->n_events = 0;
  wp_object_activate (WP_OBJECT (impl), WP_OBJECT_FEATURES_ALL, NULL,
      (GAsyncReadyCallback) test_metadata_basic_export_done, fixture);
  if (fixture->n_events < 3)
    g_main_loop_run (fixture->base.loop);
  g_assert_cmpint (fixture->n_events, ==, 3);
  g_assert_nonnull (fixture->global_metadata);
  g_assert_nonnull (fixture->proxy_metadata);
  metadata = fixture->global_metadata;

  /* setup change signals */
  g_signal_connect (fixture->proxy_metadata, "changed",
      (GCallback) test_metadata_basic_changed, fixture);
  g_signal_connect (metadata, "changed",
      (GCallback) test_metadata_basic_changed, fixture);

  /* set properties on the global and run until they are on both sides */
  fixture->n_events = 0;
  wp_metadata_set (metadata, 0, "test-key", NULL, "test-value",
      NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);
  wp_metadata_set (metadata, 15, "toast", "Spa:Int", "15", NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);
  g_main_loop_run (fixture->base.loop);
  g_assert_cmpint (fixture->n_events, ==, 4);

  /* test round 1: verify the values on the proxy */
  {
    g_autoptr (WpIterator) iter =
        wp_metadata_new_iterator (fixture->proxy_metadata, PW_ID_ANY);
    g_auto (GValue) val = G_VALUE_INIT;
    guint subject = -1;
    const gchar *key = NULL, *type = NULL, *value = NULL;
    WpMetadataItem *mi;

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "test-key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "test-value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 15);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "toast");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "Spa:Int");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "15");
    g_value_unset (&val);

    g_assert_false (wp_iterator_next (iter, &val));
  }

  /* change properties on the proxy */
  fixture->n_events = 0;
  wp_metadata_set (fixture->proxy_metadata, 15, "toast", "Spa:Int", "20",
      NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);
  wp_metadata_set (fixture->proxy_metadata, 0, "3rd.key", NULL, "3rd.value",
      NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);

  /* run until the change is on both sides */
  g_main_loop_run (fixture->base.loop);
  g_assert_cmpint (fixture->n_events, ==, 4);

  /* test round 2: verify the value change on both sides */
  {
    g_autoptr (WpIterator) iter =
        wp_metadata_new_iterator (fixture->proxy_metadata, PW_ID_ANY);
    g_auto (GValue) val = G_VALUE_INIT;
    guint subject = -1;
    const gchar *key = NULL, *type = NULL, *value = NULL;
    WpMetadataItem *mi;

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "test-key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "test-value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 15);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "toast");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "Spa:Int");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "20");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "3rd.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "3rd.value");
    g_value_unset (&val);

    g_assert_false (wp_iterator_next (iter, &val));
  }
  {
    g_autoptr (WpIterator) iter =
        wp_metadata_new_iterator (metadata, PW_ID_ANY);
    g_auto (GValue) val = G_VALUE_INIT;
    guint subject = -1;
    const gchar *key = NULL, *type = NULL, *value = NULL;
    WpMetadataItem *mi;

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "test-key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "test-value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 15);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "toast");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "Spa:Int");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "20");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "3rd.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "3rd.value");
    g_value_unset (&val);

    g_assert_false (wp_iterator_next (iter, &val));
  }

  /* change properties on the global */
  fixture->n_events = 0;
  wp_metadata_set (metadata, 0, "4th.key", NULL, "4th.value", NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);
  wp_metadata_set (metadata, 0, "test-key", NULL, "new.value",
      NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);

  /* run until the change is on both sides */
  g_main_loop_run (fixture->base.loop);
  g_assert_cmpint (fixture->n_events, ==, 4);

  /* test round 3: verify the value change on both sides */
  {
    g_autoptr (WpIterator) iter =
        wp_metadata_new_iterator (fixture->proxy_metadata, PW_ID_ANY);
    g_auto (GValue) val = G_VALUE_INIT;
    guint subject = -1;
    const gchar *key = NULL, *type = NULL, *value = NULL;
    WpMetadataItem *mi;

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "test-key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "new.value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 15);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "toast");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "Spa:Int");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "20");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "3rd.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "3rd.value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "4th.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "4th.value");
    g_value_unset (&val);

    g_assert_false (wp_iterator_next (iter, &val));
  }
  {
    g_autoptr (WpIterator) iter =
        wp_metadata_new_iterator (metadata, PW_ID_ANY);
    g_auto (GValue) val = G_VALUE_INIT;
    guint subject = -1;
    const gchar *key = NULL, *type = NULL, *value = NULL;
    WpMetadataItem *mi;

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "test-key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "new.value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 15);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "toast");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "Spa:Int");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "20");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "3rd.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "3rd.value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "4th.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "4th.value");
    g_value_unset (&val);

    g_assert_false (wp_iterator_next (iter, &val));
  }

  /* find with constraints */
  {
    g_autoptr (WpIterator) iter = wp_metadata_new_iterator (metadata, 0);
    g_auto (GValue) val = G_VALUE_INIT;
    guint subject = -1;
    const gchar *key = NULL, *type = NULL, *value = NULL;
    WpMetadataItem *mi;

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "test-key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "new.value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "3rd.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "3rd.value");
    g_value_unset (&val);

    g_assert_true (wp_iterator_next (iter, &val));
    mi = g_value_get_boxed (&val);
    subject = wp_metadata_item_get_subject (mi);
    g_assert_cmpint (subject, ==, 0);
    key = wp_metadata_item_get_key (mi);
    g_assert_cmpstr (key, ==, "4th.key");
    type = wp_metadata_item_get_value_type (mi);
    g_assert_cmpstr (type, ==, "string");
    value = wp_metadata_item_get_value (mi);
    g_assert_cmpstr (value, ==, "4th.value");
    g_value_unset (&val);

    g_assert_false (wp_iterator_next (iter, &val));
  }
  {
    const gchar *value = NULL, *type = NULL;
    value = wp_metadata_find (metadata, 0, "3rd.key", &type);
    g_assert_cmpstr (type, ==, "string");
    g_assert_cmpstr (value, ==, "3rd.value");
  }

  /* the callback is called once the value is stored, or right away if it is
     already stored */
  {
    gboolean done = FALSE;

    wp_metadata_set (metadata, 0, "5th.key", NULL, "5th.value", NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    g_assert_false (done);
    g_assert_null (wp_metadata_find (metadata, 0, "5th.key", NULL));
    while (!done)
      g_main_context_iteration (fixture->base.context, TRUE);
    g_assert_cmpstr (wp_metadata_find (metadata, 0, "5th.key", NULL), ==,
        "5th.value");

    done = FALSE;
    wp_metadata_set (metadata, 0, "5th.key", NULL, "5th.value", NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    g_assert_true (done);

    /* a stored value waits for the earlier changes */
    done = FALSE;
    wp_metadata_set (metadata, 0, "6th.key", NULL, "6th.value",
        NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);
    wp_metadata_set (metadata, 0, "5th.key", NULL, "5th.value", NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    g_assert_false (done);
    while (!done)
      g_main_context_iteration (fixture->base.context, TRUE);
    g_assert_cmpstr (wp_metadata_find (metadata, 0, "6th.key", NULL), ==,
        "6th.value");

    /* wait for the changes on the other side too */
    while (!wp_metadata_find (fixture->proxy_metadata, 0, "6th.key", NULL))
      g_main_context_iteration (fixture->base.context, TRUE);
  }

  /* a refused change fails, and does not hold back the later ones */
  {
    gboolean failed = FALSE, done = FALSE;

    wp_metadata_set (metadata, 9999, "no.subject", NULL, "value", NULL,
        (GAsyncReadyCallback) test_metadata_set_failed, &failed);
    wp_metadata_set (metadata, 0, "7th.key", NULL, "7th.value", NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    while (!done)
      g_main_context_iteration (fixture->base.context, TRUE);
    g_assert_true (failed);

    /* wait for the change on the other side too */
    while (!wp_metadata_find (fixture->proxy_metadata, 0, "7th.key", NULL))
      g_main_context_iteration (fixture->base.context, TRUE);
  }

  /* the clear callback is called once nothing is stored, or right away if
     nothing is stored */
  {
    gboolean done = FALSE;

    wp_metadata_clear (metadata, NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    g_assert_false (done);
    while (!done)
      g_main_context_iteration (fixture->base.context, TRUE);
    {
      g_autoptr (WpIterator) it = wp_metadata_new_iterator (metadata,
          PW_ID_ANY);
      g_auto (GValue) val = G_VALUE_INIT;
      g_assert_false (wp_iterator_next (it, &val));
    }

    done = FALSE;
    wp_metadata_clear (metadata, NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    g_assert_true (done);

    /* nothing is stored once the earlier changes are applied */
    done = FALSE;
    wp_metadata_set (metadata, 0, "8th.key", NULL, "8th.value", NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    while (!done)
      g_main_context_iteration (fixture->base.context, TRUE);
    while (!wp_metadata_find (fixture->proxy_metadata, 0, "8th.key", NULL))
      g_main_context_iteration (fixture->base.context, TRUE);
    done = FALSE;
    wp_metadata_set (metadata, 0, "8th.key", NULL, NULL, NULL,
        (GAsyncReadyCallback) test_metadata_set_ok, NULL);
    wp_metadata_clear (metadata, NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    while (!done)
      g_main_context_iteration (fixture->base.context, TRUE);

    /* the last key can also be removed on the other side just before */
    for (guint i = 0; i < 2; i++) {
      done = FALSE;
      wp_metadata_set (metadata, 0, "9th.key", NULL, "9th.value", NULL,
          (GAsyncReadyCallback) test_metadata_set_done, &done);
      while (!done ||
          !wp_metadata_find (fixture->proxy_metadata, 0, "9th.key", NULL))
        g_main_context_iteration (fixture->base.context, TRUE);

      done = FALSE;
      wp_impl_metadata_set (impl, 0, "9th.key", NULL, NULL);
      if (i == 0)
        wp_metadata_clear (metadata, NULL,
            (GAsyncReadyCallback) test_metadata_set_done, &done);
      else
        wp_metadata_set (metadata, 0, NULL, NULL, NULL, NULL,
            (GAsyncReadyCallback) test_metadata_set_done, &done);
      g_assert_false (done);
      while (!done)
        g_main_context_iteration (fixture->base.context, TRUE);
    }

    /* wait for the changes on the other side too */
    while (wp_metadata_find (fixture->proxy_metadata, 0, "test-key", NULL) ||
        wp_metadata_find (fixture->proxy_metadata, 15, "toast", NULL) ||
        wp_metadata_find (fixture->proxy_metadata, 0, "8th.key", NULL) ||
        wp_metadata_find (fixture->proxy_metadata, 0, "9th.key", NULL))
      g_main_context_iteration (fixture->base.context, TRUE);
  }

  /* destroy impl metadata */
  fixture->n_events = 0;
  g_clear_object (&impl);

  /* run until objects are destroyed */
  g_main_loop_run (fixture->base.loop);
  g_assert_cmpint (fixture->n_events, ==, 2);
  g_assert_null (fixture->global_metadata);
  g_assert_null (fixture->proxy_metadata);
}

static gboolean
test_metadata_append_key (const GValue * item, GValue * ret, gpointer data)
{
  g_string_append (data, wp_metadata_item_get_key (g_value_get_boxed (item)));
  return TRUE;
}

static void
test_metadata_iterator_fold (TestFixture *fixture, gconstpointer data)
{
  g_autoptr (WpImplMetadata) metadata =
      wp_impl_metadata_new (fixture->base.core);
  g_autoptr (WpIterator) all = NULL;
  g_autoptr (WpIterator) subject = NULL;
  g_autoptr (GString) keys = g_string_new (NULL);

  wp_impl_metadata_set (metadata, 0, "a", NULL, "1");
  wp_impl_metadata_set (metadata, 1, "b", NULL, "2");
  wp_impl_metadata_set (metadata, 0, "c", NULL, "3");
  test_object_activate (&fixture->base, WP_OBJECT (metadata),
      WP_OBJECT_FEATURES_ALL);

  all = wp_impl_metadata_new_iterator (metadata, PW_ID_ANY);
  g_assert_true (wp_iterator_fold (all, test_metadata_append_key, NULL, keys));
  g_assert_cmpstr (keys->str, ==, "abc");

  g_string_truncate (keys, 0);
  subject = wp_impl_metadata_new_iterator (metadata, 0);
  g_assert_true (wp_iterator_fold (subject, test_metadata_append_key, NULL,
      keys));
  g_assert_cmpstr (keys->str, ==, "ac");
}

static void
test_metadata_impl_changed (WpImplMetadata *impl, guint32 subject,
    const gchar *key, const gchar *type, const gchar *value,
    TestFixture *fixture)
{
  fixture->n_events++;
}

/* the values are kept when deactivated, and exported again when activated */
static void
test_metadata_impl_reactivate (WpImplMetadata *impl, TestFixture *fixture)
{
  g_autoptr (WpMetadata) proxy = NULL;

  wp_impl_metadata_set (impl, 0, "kept", NULL, "k");
  wp_object_deactivate (WP_OBJECT (impl), WP_OBJECT_FEATURES_ALL);
  g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "kept", NULL), ==, "k");
  wp_impl_metadata_set (impl, 0, "inactive", NULL, "i");
  while (wp_object_manager_get_n_objects (fixture->proxy_om) > 0)
    g_main_context_iteration (fixture->base.context, TRUE);

  test_object_activate (&fixture->base, WP_OBJECT (impl),
      WP_OBJECT_FEATURES_ALL);
  while (!(proxy = wp_object_manager_lookup (fixture->proxy_om,
              WP_TYPE_METADATA, NULL)) ||
      !wp_metadata_find (proxy, 0, "kept", NULL) ||
      !wp_metadata_find (proxy, 0, "inactive", NULL)) {
    g_clear_object (&proxy);
    g_main_context_iteration (fixture->base.context, TRUE);
  }
}

static void
test_metadata_impl (TestFixture *fixture, gconstpointer data)
{
  g_autoptr (WpImplMetadata) impl = NULL;
  const gchar *type = NULL;

  wp_object_manager_add_interest (fixture->proxy_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s", "impl",
      NULL);
  wp_object_manager_request_object_features (fixture->proxy_om,
      WP_TYPE_METADATA, WP_OBJECT_FEATURES_ALL);
  test_object_manager_install (fixture->proxy_om);

  /* the values set before the export are its initial values */
  impl = wp_impl_metadata_new_full (fixture->base.core, "impl", NULL);
  wp_impl_metadata_set (impl, 0, "initial", NULL, "1");
  g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "initial", &type), ==, "1");
  g_assert_cmpstr (type, ==, "string");
  test_object_activate (&fixture->base, WP_OBJECT (impl),
      WP_OBJECT_FEATURES_ALL);
  g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "initial", NULL), ==, "1");

  while (!(fixture->proxy_metadata = wp_object_manager_lookup (
              fixture->proxy_om, WP_TYPE_METADATA, NULL)))
    g_main_context_iteration (fixture->base.context, TRUE);
  g_object_unref (fixture->proxy_metadata);
  while (!wp_metadata_find (fixture->proxy_metadata, 0, "initial", NULL))
    g_main_context_iteration (fixture->base.context, TRUE);

  /* our changes are stored right away */
  g_signal_connect (impl, "changed", (GCallback) test_metadata_impl_changed,
      fixture);
  fixture->n_events = 0;
  wp_impl_metadata_set (impl, 15, "toast", "Spa:Int", "15");
  g_assert_cmpint (fixture->n_events, ==, 1);
  g_assert_cmpstr (wp_impl_metadata_find (impl, 15, "toast", &type), ==, "15");
  g_assert_cmpstr (type, ==, "Spa:Int");
  while (!wp_metadata_find (fixture->proxy_metadata, 15, "toast", NULL))
    g_main_context_iteration (fixture->base.context, TRUE);

  /* the changes of other clients come back */
  fixture->n_events = 0;
  wp_metadata_set (fixture->proxy_metadata, 0, "remote", NULL, "r", NULL,
      (GAsyncReadyCallback) test_metadata_set_ok, NULL);
  while (!wp_impl_metadata_find (impl, 0, "remote", NULL))
    g_main_context_iteration (fixture->base.context, TRUE);
  g_assert_cmpint (fixture->n_events, ==, 1);
  g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "remote", NULL), ==, "r");

  /* a change of another client that is not handled yet by the main thread
     does not override our later change */
  {
    gboolean done = FALSE;

    wp_metadata_set (fixture->proxy_metadata, 0, "race", NULL, "remote", NULL,
        (GAsyncReadyCallback) test_metadata_set_done, &done);
    g_main_context_iteration (fixture->base.context, FALSE);
    g_usleep (G_USEC_PER_SEC / 5);
    wp_impl_metadata_set (impl, 0, "race", NULL, "local");
    while (!done ||
        g_strcmp0 (wp_metadata_find (fixture->proxy_metadata, 0, "race", NULL),
            "local"))
      g_main_context_iteration (fixture->base.context, TRUE);
    g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "race", NULL), ==,
        "local");
  }

  /* clearing removes all the values */
  fixture->n_events = 0;
  wp_impl_metadata_clear (impl);
  g_assert_cmpint (fixture->n_events, ==, 2);
  g_assert_null (wp_impl_metadata_find (impl, 0, "initial", NULL));
  g_assert_null (wp_impl_metadata_find (impl, 15, "toast", NULL));
  g_assert_null (wp_impl_metadata_find (impl, 0, "remote", NULL));
  g_assert_null (wp_impl_metadata_find (impl, 0, "race", NULL));
  while (wp_metadata_find (fixture->proxy_metadata, 0, "initial", NULL) ||
      wp_metadata_find (fixture->proxy_metadata, 0, "race", NULL) ||
      wp_metadata_find (fixture->proxy_metadata, 15, "toast", NULL) ||
      wp_metadata_find (fixture->proxy_metadata, 0, "remote", NULL))
    g_main_context_iteration (fixture->base.context, TRUE);
  fixture->proxy_metadata = NULL;

  test_metadata_impl_reactivate (impl, fixture);
}

/* without a client context, the metadata is exported on the core */
static void
test_metadata_impl_no_client_context (TestFixture *fixture,
    gconstpointer data)
{
  g_autoptr (WpImplMetadata) impl = NULL;
  gboolean done = FALSE;

  wp_object_manager_add_interest (fixture->proxy_om, WP_TYPE_METADATA,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "metadata.name", "=s", "impl",
      NULL);
  wp_object_manager_request_object_features (fixture->proxy_om,
      WP_TYPE_METADATA, WP_OBJECT_FEATURES_ALL);
  test_object_manager_install (fixture->proxy_om);

  impl = wp_impl_metadata_new_full (fixture->base.core, "impl", NULL);
  wp_impl_metadata_set (impl, 0, "initial", NULL, "1");
  test_object_activate (&fixture->base, WP_OBJECT (impl),
      WP_OBJECT_FEATURES_ALL);

  while (!(fixture->proxy_metadata = wp_object_manager_lookup (
              fixture->proxy_om, WP_TYPE_METADATA, NULL)))
    g_main_context_iteration (fixture->base.context, TRUE);
  g_object_unref (fixture->proxy_metadata);
  while (!wp_metadata_find (fixture->proxy_metadata, 0, "initial", NULL))
    g_main_context_iteration (fixture->base.context, TRUE);

  /* our changes are stored right away */
  wp_impl_metadata_set (impl, 0, "local", NULL, "l");
  g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "local", NULL), ==, "l");

  /* the changes of other clients come back without a change of ours */
  g_signal_connect (impl, "changed", (GCallback) test_metadata_impl_changed,
      fixture);
  fixture->n_events = 0;
  wp_metadata_set (fixture->proxy_metadata, 0, "remote", NULL, "r", NULL,
      (GAsyncReadyCallback) test_metadata_set_done, &done);
  while (!done || !wp_impl_metadata_find (impl, 0, "remote", NULL))
    g_main_context_iteration (fixture->base.context, TRUE);
  g_assert_cmpint (fixture->n_events, ==, 1);
  g_assert_cmpstr (wp_impl_metadata_find (impl, 0, "remote", NULL), ==, "r");
  fixture->proxy_metadata = NULL;

  test_metadata_impl_reactivate (impl, fixture);
}

gint
main (gint argc, gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);
  wp_init (WP_INIT_ALL);

  g_test_add ("/wp/metadata/basic", TestFixture, NULL,
      test_metadata_setup, test_metadata_basic, test_metadata_teardown);
  g_test_add ("/wp/metadata/iterator-fold", TestFixture, NULL,
      test_metadata_setup, test_metadata_iterator_fold, test_metadata_teardown);
  g_test_add ("/wp/metadata/impl", TestFixture, NULL,
      test_metadata_setup, test_metadata_impl, test_metadata_teardown);
  g_test_add ("/wp/metadata/impl-no-client-context", TestFixture, NULL,
      test_metadata_setup_no_client_context,
      test_metadata_impl_no_client_context, test_metadata_teardown);

  return g_test_run ();
}
