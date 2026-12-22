/* WirePlumber
 *
 * Copyright © 2021 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#include <math.h>
#include <spa/pod/iter.h>
#include <spa/param/audio/raw.h>
#include <pipewire/keys.h>

#include "audio-mixer.h"
#include "wpenums.h"
#include "object-manager.h"
#include "proxy-interfaces.h"
#include "device.h"
#include "spa-type.h"
#include "connection.h"
#include "log.h"
#include "core.h"

WP_DEFINE_LOCAL_LOG_TOPIC ("wp-audio-mixer")

struct volume {
  uint8_t channels;
  float values[SPA_AUDIO_MAX_CHANNELS];
};

struct channel_map {
  uint8_t channels;
  uint32_t map[SPA_AUDIO_MAX_CHANNELS];
};

struct stream_info {
  gboolean valid;

  guint32 device_id;
  gint32 route_index;
  gint32 route_device;

  struct volume volume;
  struct volume monitorVolume;
  struct channel_map map;
  gboolean mute;
  gboolean monitorMute;
  float svolume;
};

/* WpAudioMixer */

/*! \defgroup wpaudiomixer WpAudioMixer */
/*!
 * \struct WpAudioMixer
 *
 * WpAudioMixer gets and sets the volume and mute controls of audio streams.
 * If the node of a stream belongs to a device with routes, the controls of
 * the active route of that node are used, so that they are saved by the
 * device. Otherwise the "Props" param of the stream is used.
 *
 * The volumes are given and returned in the scale that is set with
 * wp_audio_mixer_set_scale(), or with the "scale" argument of the plugin
 * ("linear" or "cubic"), which is linear by default.
 *
 * The getters return the controls as PipeWire last reported them, so a change
 * done with a setter is only returned once PipeWire has applied it.
 *
 * When activated with the WP_PLUGIN_FEATURE_ENABLED feature, the mixer
 * starts tracking the audio streams and the audio devices.
 *
 * \gproperties
 *
 * \gproperty{scale, WpAudioMixerScale, G_PARAM_READWRITE,
 *   The scale of the volumes}
 *
 * \gsignals
 *
 * \par changed
 * \parblock
 * \code
 * void
 * changed_callback (WpAudioMixer * self,
 *                   WpAudioStream * stream,
 *                   gpointer user_data)
 * \endcode
 * Emitted when the volume or mute controls of a stream change.
 *
 * Parameters:
 * - `stream` - the stream whose controls changed
 *
 * Flags: G_SIGNAL_RUN_LAST
 * \endparblock
 */

struct _WpAudioMixer
{
  WpPlugin parent;
  WpObjectManager *om;
  GHashTable *streams;

  /* properties */
  WpAudioMixerScale scale;
};

enum {
  SIGNAL_CHANGED,
  N_SIGNALS
};

enum {
  PROP_0,
  PROP_SCALE,
};

static guint signals[N_SIGNALS] = {0};

G_DEFINE_TYPE (WpAudioMixer, wp_audio_mixer, WP_TYPE_PLUGIN)

static void
wp_audio_mixer_init (WpAudioMixer * self)
{
}

static void
wp_audio_mixer_get_property (GObject * object, guint property_id,
    GValue * value, GParamSpec * pspec)
{
  WpAudioMixer *self = WP_AUDIO_MIXER (object);

  switch (property_id) {
  case PROP_SCALE:
    g_value_set_enum (value, self->scale);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static void
wp_audio_mixer_set_property (GObject * object, guint property_id,
    const GValue * value, GParamSpec * pspec)
{
  WpAudioMixer *self = WP_AUDIO_MIXER (object);

  switch (property_id) {
  case PROP_SCALE:
    self->scale = g_value_get_enum (value);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}

static gboolean
stream_info_fill (struct stream_info * info, WpSpaPod * props)
{
  g_autoptr (WpSpaPod) channelVolumes = NULL;
  g_autoptr (WpSpaPod) channelMap = NULL;
  g_autoptr (WpSpaPod) monitorVolumes = NULL;

  if (!wp_spa_pod_get_object (props, NULL,
          "mute", "b", &info->mute,
          "channelVolumes", "P", &channelVolumes,
          NULL))
    return FALSE;

  /* default values */
  info->svolume = 1.0;

  wp_spa_pod_get_object (props, NULL,
      "channelMap", "?P", &channelMap,
      "volume",     "?f", &info->svolume,
      "monitorVolumes", "?P", &monitorVolumes,
      "monitorMute", "?b", &info->monitorMute,
      NULL);

  info->volume.channels = spa_pod_copy_array (
      wp_spa_pod_get_spa_pod (channelVolumes), SPA_TYPE_Float,
      info->volume.values, SPA_AUDIO_MAX_CHANNELS);

  if (channelMap)
    info->map.channels = spa_pod_copy_array (
        wp_spa_pod_get_spa_pod (channelMap), SPA_TYPE_Id,
        info->map.map, SPA_AUDIO_MAX_CHANNELS);

  if (monitorVolumes)
    info->monitorVolume.channels = spa_pod_copy_array (
        wp_spa_pod_get_spa_pod (monitorVolumes), SPA_TYPE_Float,
        info->monitorVolume.values, SPA_AUDIO_MAX_CHANNELS);

  info->valid = TRUE;
  return TRUE;
}

static void
collect_stream_info (WpAudioMixer * self, struct stream_info *info,
    WpAudioStream * stream)
{
  g_autoptr (WpPipewireObject) node =
      WP_PIPEWIRE_OBJECT (wp_stream_get_node (WP_STREAM (stream)));
  g_autoptr (WpPipewireObject) dev = NULL;
  const gchar *str = NULL;
  gboolean have_volume = FALSE;

  info->device_id = SPA_ID_INVALID;
  info->route_index = -1;
  info->route_device = -1;

  if (!node)
    return;

  if ((str = wp_pipewire_object_get_property (node, PW_KEY_DEVICE_ID))) {
    dev = wp_object_manager_lookup (self->om, WP_TYPE_DEVICE,
        WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=s", str, NULL);
  }

  if (dev && (str = wp_pipewire_object_get_property (node,
          "card.profile.device"))) {
    gint32 p_device = atoi (str);
    g_autoptr (WpIterator) it = NULL;
    g_auto (GValue) val = G_VALUE_INIT;

    it = wp_pipewire_object_enum_params_sync (dev, "Route", NULL);
    for (; it && wp_iterator_next (it, &val); g_value_unset (&val)) {
      WpSpaPod *param = g_value_get_boxed (&val);
      gint32 r_index = -1, r_device = -1;
      g_autoptr (WpSpaPod) props = NULL;

      if (!wp_spa_pod_get_object (param, NULL,
              "index", "i", &r_index,
              "device", "i", &r_device,
              "props", "P", &props,
              NULL))
        continue;
      if (r_device != p_device)
        continue;

      if (props && stream_info_fill (info, props)) {
        info->device_id = wp_proxy_get_bound_id (WP_PROXY (dev));
        info->route_index = r_index;
        info->route_device = r_device;
        have_volume = TRUE;
        g_value_unset (&val);
        break;
      }
    }
  }

  if (!have_volume) {
    g_autoptr (WpIterator) it = NULL;
    g_auto (GValue) val = G_VALUE_INIT;

    it = wp_stream_enum_params_sync (WP_STREAM (stream), "Props");
    for (; it && wp_iterator_next (it, &val); g_value_unset (&val)) {
      WpSpaPod *param = g_value_get_boxed (&val);
      if (stream_info_fill (info, param)) {
        g_value_unset (&val);
        break;
      }
    }
  }
}

static void on_objects_changed (WpObjectManager * om, WpAudioMixer * self);

static void
on_sync_done (WpConnection * connection, GAsyncResult * res,
    WpAudioMixer * self)
{
  g_autoptr (GError) error = NULL;
  if (wp_connection_sync_finish (connection, res, &error) < 0)
    wp_warning_object (connection, "sync error: %s", error->message);
  if (self->om)
    on_objects_changed (self->om, self);
}

static void
on_params_changed (GObject * obj, const gchar * param_name,
    WpAudioMixer * self)
{
  if ((WP_IS_STREAM (obj) && !g_strcmp0 (param_name, "Props")) ||
      (WP_IS_DEVICE (obj) && !g_strcmp0 (param_name, "Route"))) {
    g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));
    wp_connection_sync_closure (wp_core_get_connection (core), NULL,
        g_cclosure_new_object (G_CALLBACK (on_sync_done), G_OBJECT (self)));
  }
}

static void
on_objects_changed (WpObjectManager * om, WpAudioMixer * self)
{
  g_autoptr (WpIterator) it =
      wp_object_manager_new_filtered_iterator (om, WP_TYPE_AUDIO_STREAM, NULL);
  g_auto (GValue) val = G_VALUE_INIT;

  for (; wp_iterator_next (it, &val); g_value_unset (&val)) {
    WpAudioStream *stream = g_value_get_object (&val);
    struct stream_info *stored;
    struct stream_info info;

    stored = g_hash_table_lookup (self->streams, stream);
    if (!stored) {
      stored = g_slice_new0 (struct stream_info);
      g_hash_table_insert (self->streams, g_object_ref (stream), stored);
    }

    memset (&info, 0, sizeof (info));
    collect_stream_info (self, &info, stream);
    if (memcmp (stored, &info, sizeof (struct stream_info)) != 0) {
      *stored = info;
      wp_debug_object (self, "stream %p of node %u changed volume props",
          stream, wp_stream_get_node_bound_id (WP_STREAM (stream)));
      g_signal_emit (self, signals[SIGNAL_CHANGED], 0, stream);
    }
  }
}

static void
on_object_added (WpObjectManager * om, GObject * obj, WpAudioMixer * self)
{
  g_signal_connect (obj, "params-changed", G_CALLBACK (on_params_changed),
      self);
}

static void
on_object_removed (WpObjectManager * om, GObject * obj, WpAudioMixer * self)
{
  g_signal_handlers_disconnect_by_func (obj, G_CALLBACK (on_params_changed),
      self);
  if (WP_IS_AUDIO_STREAM (obj) && self->streams)
    g_hash_table_remove (self->streams, obj);
}

static void
stream_info_free (gpointer info)
{
  g_slice_free (struct stream_info, info);
}

static void
clear_streams (WpAudioMixer * self)
{
  if (self->om) {
    g_autoptr (WpIterator) it = wp_object_manager_new_iterator (self->om);
    g_auto (GValue) val = G_VALUE_INIT;

    for (; wp_iterator_next (it, &val); g_value_unset (&val)) {
      GObject *obj = g_value_get_object (&val);
      on_object_removed (self->om, obj, self);
    }
  }

  g_clear_object (&self->om);
  g_clear_pointer (&self->streams, g_hash_table_unref);
}

static void
on_om_installed (WpObjectManager * om, GAsyncResult * res, gpointer d)
{
  g_autoptr (WpTransition) transition = WP_TRANSITION (d);
  WpAudioMixer * self = wp_transition_get_source_object (transition);
  g_autoptr (GError) error = NULL;

  /* ignore an object manager that was dropped while installing */
  if (om != self->om)
    return;

  if (!wp_object_activate_finish (WP_OBJECT (om), res, &error)) {
    /* disable() only runs while enabled, so clean up here */
    clear_streams (self);
    wp_transition_return_error (transition, g_steal_pointer (&error));
    return;
  }

  wp_object_update_features (WP_OBJECT (self), WP_PLUGIN_FEATURE_ENABLED, 0);
}

static void
wp_audio_mixer_enable (WpPlugin * plugin, WpTransition * transition)
{
  WpAudioMixer * self = WP_AUDIO_MIXER (plugin);
  g_autoptr (WpCore) core = wp_object_get_core (WP_OBJECT (self));

  g_return_if_fail (self->om == NULL);

  self->streams = g_hash_table_new_full (g_direct_hash, g_direct_equal,
      g_object_unref, stream_info_free);

  self->om = wp_object_manager_new (core);
  wp_object_manager_add_interest (self->om, WP_TYPE_AUDIO_STREAM, NULL);
  wp_object_manager_add_interest (self->om, WP_TYPE_DEVICE,
      WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY, "media.class", "=s",
      "Audio/Device", NULL);
  wp_object_manager_request_object_features (self->om,
      WP_TYPE_GLOBAL_PROXY, WP_OBJECT_FEATURES_ALL);
  g_signal_connect_object (self->om, "objects-changed",
      G_CALLBACK (on_objects_changed), self, 0);
  g_signal_connect_object (self->om, "object-added",
      G_CALLBACK (on_object_added), self, 0);
  g_signal_connect_object (self->om, "object-removed",
      G_CALLBACK (on_object_removed), self, 0);
  wp_object_activate (WP_OBJECT (self->om),
      WP_OBJECT_MANAGER_FEATURE_INSTALLED, NULL,
      (GAsyncReadyCallback) on_om_installed, g_object_ref (transition));
}

static void
wp_audio_mixer_disable (WpPlugin * plugin)
{
  clear_streams (WP_AUDIO_MIXER (plugin));
}

static void
wp_audio_mixer_constructed (GObject * object)
{
  WpAudioMixer *self = WP_AUDIO_MIXER (object);
  WpSpaJson *args = wp_plugin_get_arguments (WP_PLUGIN (self));
  g_autofree gchar *scale = NULL;

  if (args && wp_spa_json_object_get (args, "scale", "s", &scale, NULL)) {
    g_autoptr (GEnumClass) klass = g_type_class_ref (WP_TYPE_AUDIO_MIXER_SCALE);
    GEnumValue *value = g_enum_get_value_by_nick (klass, scale);
    if (value)
      self->scale = value->value;
    else
      wp_warning_object (self, "invalid scale '%s', using linear", scale);
  }

  G_OBJECT_CLASS (wp_audio_mixer_parent_class)->constructed (object);
}

static void
wp_audio_mixer_class_init (WpAudioMixerClass * klass)
{
  GObjectClass *object_class = (GObjectClass *) klass;
  WpPluginClass *plugin_class = (WpPluginClass *) klass;

  object_class->constructed = wp_audio_mixer_constructed;
  object_class->set_property = wp_audio_mixer_set_property;
  object_class->get_property = wp_audio_mixer_get_property;

  plugin_class->enable = wp_audio_mixer_enable;
  plugin_class->disable = wp_audio_mixer_disable;

  g_object_class_install_property (object_class, PROP_SCALE,
      g_param_spec_enum ("scale", "scale", "The scale of the volumes",
          WP_TYPE_AUDIO_MIXER_SCALE, WP_AUDIO_MIXER_SCALE_LINEAR,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  signals[SIGNAL_CHANGED] = g_signal_new (
      "changed", G_TYPE_FROM_CLASS (klass),
      G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
      WP_TYPE_AUDIO_STREAM);
}

static inline gdouble
volume_from_linear (float vol, WpAudioMixerScale scale)
{
  if (vol <= 0.0f)
    return 0.0;
  else if (scale == WP_AUDIO_MIXER_SCALE_CUBIC)
    return cbrt (vol);
  else
    return vol;
}

static inline float
volume_to_linear (gdouble vol, WpAudioMixerScale scale)
{
  if (vol <= 0.0)
    return 0.0;
  else if (scale == WP_AUDIO_MIXER_SCALE_CUBIC)
    return vol * vol * vol;
  else
    return vol;
}

static WpSpaPod *
volume_to_pod (const struct volume *volume)
{
  g_autoptr (WpSpaPodBuilder) b = wp_spa_pod_builder_new_array ();
  for (guint i = 0; i < volume->channels; i++)
    wp_spa_pod_builder_add_float (b, volume->values[i]);
  return wp_spa_pod_builder_end (b);
}

/* Gets the props of the stream, if they have the volume and mute controls */
static struct stream_info *
get_stream_info (WpAudioMixer * self, WpAudioStream * stream)
{
  struct stream_info *info = self->streams ?
      g_hash_table_lookup (self->streams, stream) : NULL;
  return (info && info->valid) ? info : NULL;
}

/* Sets one prop on the active route of the device, or on the stream */
static gint
set_prop (WpAudioMixer * self, WpAudioStream * stream, struct stream_info *info,
    const gchar * name, WpSpaPod * value)
{
  g_autoptr (WpSpaPod) v = value;
  g_autoptr (WpSpaPod) props = NULL;
  g_autoptr (WpPipewireObject) device = NULL;

  if (info->device_id == SPA_ID_INVALID) {
    const gchar *names[] = { name };
    WpSpaPod *values[] = { v };
    return wp_stream_set_props_param_array (WP_STREAM (stream), 1, names,
        values);
  }

  device = wp_object_manager_lookup (self->om, WP_TYPE_DEVICE,
      WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u", info->device_id, NULL);
  g_return_val_if_fail (device != NULL, -ENOENT);

  props = wp_spa_pod_new_object ("Spa:Pod:Object:Param:Props", "Props",
      name, "P", v, NULL);

  return wp_pipewire_object_set_param (device, "Route", 0,
      wp_spa_pod_new_object (
          "Spa:Pod:Object:Param:Route", "Route",
          "index", "i", info->route_index,
          "device", "i", info->route_device,
          "props", "P", props,
          "save", "b", true,
          NULL));
}

/*!
 * \brief Gets the scale of the volumes
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \returns the scale of the volumes
 */
WpAudioMixerScale
wp_audio_mixer_get_scale (WpAudioMixer *self)
{
  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), WP_AUDIO_MIXER_SCALE_LINEAR);
  return self->scale;
}

/*!
 * \brief Sets the scale of the volumes that are given to and returned by the
 *    audio mixer
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param scale the scale of the volumes
 */
void
wp_audio_mixer_set_scale (WpAudioMixer *self, WpAudioMixerScale scale)
{
  g_return_if_fail (WP_IS_AUDIO_MIXER (self));
  self->scale = scale;
}

/*!
 * \brief Gets the volume of a stream
 *
 * This is the volume of the first channel, or the volume of the stream if it
 * has no channels.
 *
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param volume (out): the volume
 * \returns TRUE if the stream has a volume control, FALSE otherwise
 */
gboolean
wp_audio_mixer_get_volume (WpAudioMixer *self, WpAudioStream *stream,
    gdouble *volume)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), FALSE);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), FALSE);
  g_return_val_if_fail (volume, FALSE);

  info = get_stream_info (self, stream);
  if (!info)
    return FALSE;

  *volume = volume_from_linear (info->volume.channels > 0 ?
      info->volume.values[0] : info->svolume, self->scale);
  return TRUE;
}

/*!
 * \brief Sets the volume of all the channels of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param volume the volume
 * \returns the sequence number of the request (>= 0), or a negative errno;
 *    -ENOTSUP if the stream does not have the control
 */
gint
wp_audio_mixer_set_volume (WpAudioMixer *self, WpAudioStream *stream,
    gdouble volume)
{
  struct stream_info *info;
  struct volume v;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), -EINVAL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), -EINVAL);

  info = get_stream_info (self, stream);
  if (!info || info->volume.channels == 0)
    return -ENOTSUP;

  v = info->volume;
  for (guint i = 0; i < v.channels; i++)
    v.values[i] = volume_to_linear (volume, self->scale);

  return set_prop (self, stream, info, "channelVolumes", volume_to_pod (&v));
}

/*!
 * \brief Gets the mute state of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param mute (out): the mute state
 * \returns TRUE if the stream has a mute control, FALSE otherwise
 */
gboolean
wp_audio_mixer_get_mute (WpAudioMixer *self, WpAudioStream *stream,
    gboolean *mute)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), FALSE);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), FALSE);
  g_return_val_if_fail (mute, FALSE);

  info = get_stream_info (self, stream);
  if (!info)
    return FALSE;

  *mute = info->mute;
  return TRUE;
}

/*!
 * \brief Sets the mute state of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param mute the mute state
 * \returns the sequence number of the request (>= 0), or a negative errno;
 *    -ENOTSUP if the stream does not have the control
 */
gint
wp_audio_mixer_set_mute (WpAudioMixer *self, WpAudioStream *stream,
    gboolean mute)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), -EINVAL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), -EINVAL);

  info = get_stream_info (self, stream);
  if (!info)
    return -ENOTSUP;

  return set_prop (self, stream, info, "mute", wp_spa_pod_new_boolean (mute));
}

/*!
 * \brief Gets the monitor volume of a stream
 *
 * This is the monitor volume of the first channel.
 *
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param volume (out): the monitor volume
 * \returns TRUE if the stream has a monitor volume control, FALSE otherwise
 */
gboolean
wp_audio_mixer_get_monitor_volume (WpAudioMixer *self, WpAudioStream *stream,
    gdouble *volume)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), FALSE);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), FALSE);
  g_return_val_if_fail (volume, FALSE);

  info = get_stream_info (self, stream);
  if (!info || info->monitorVolume.channels == 0)
    return FALSE;

  *volume = volume_from_linear (info->monitorVolume.values[0], self->scale);
  return TRUE;
}

/*!
 * \brief Sets the monitor volume of all the channels of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param volume the monitor volume
 * \returns the sequence number of the request (>= 0), or a negative errno;
 *    -ENOTSUP if the stream does not have the control
 */
gint
wp_audio_mixer_set_monitor_volume (WpAudioMixer *self, WpAudioStream *stream,
    gdouble volume)
{
  struct stream_info *info;
  struct volume v;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), -EINVAL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), -EINVAL);

  info = get_stream_info (self, stream);
  if (!info || info->monitorVolume.channels == 0)
    return -ENOTSUP;

  v = info->monitorVolume;
  for (guint i = 0; i < v.channels; i++)
    v.values[i] = volume_to_linear (volume, self->scale);

  return set_prop (self, stream, info, "monitorVolumes", volume_to_pod (&v));
}

/*!
 * \brief Gets the monitor mute state of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param mute (out): the monitor mute state
 * \returns TRUE if the stream has a mute control, FALSE otherwise
 */
gboolean
wp_audio_mixer_get_monitor_mute (WpAudioMixer *self, WpAudioStream *stream,
    gboolean *mute)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), FALSE);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), FALSE);
  g_return_val_if_fail (mute, FALSE);

  info = get_stream_info (self, stream);
  if (!info)
    return FALSE;

  *mute = info->monitorMute;
  return TRUE;
}

/*!
 * \brief Sets the monitor mute state of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param mute the monitor mute state
 * \returns the sequence number of the request (>= 0), or a negative errno;
 *    -ENOTSUP if the stream does not have the control
 */
gint
wp_audio_mixer_set_monitor_mute (WpAudioMixer *self, WpAudioStream *stream,
    gboolean mute)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), -EINVAL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), -EINVAL);

  info = get_stream_info (self, stream);
  if (!info)
    return -ENOTSUP;

  return set_prop (self, stream, info, "monitorMute",
      wp_spa_pod_new_boolean (mute));
}

/*!
 * \brief Gets the number of channels of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \returns the number of channels with a volume control
 */
guint
wp_audio_mixer_get_n_channels (WpAudioMixer *self, WpAudioStream *stream)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), 0);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), 0);

  info = get_stream_info (self, stream);
  return info ? info->volume.channels : 0;
}

/*!
 * \brief Gets the name of a channel of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param channel the index of the channel
 * \returns (transfer none) (nullable): the short name of the channel
 *    position, such as "FL", or NULL if it is not known
 */
const gchar *
wp_audio_mixer_get_channel_name (WpAudioMixer *self, WpAudioStream *stream,
    guint channel)
{
  struct stream_info *info;
  WpSpaIdValue v;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), NULL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), NULL);

  info = get_stream_info (self, stream);
  if (!info || channel >= info->map.channels)
    return NULL;

  v = wp_spa_id_table_find_value (
      wp_spa_id_table_from_name ("Spa:Enum:AudioChannel"),
      info->map.map[channel]);
  return v ? wp_spa_id_value_short_name (v) : NULL;
}

/*!
 * \brief Gets the volume of a channel of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param channel the index of the channel
 * \param volume (out): the volume
 * \returns TRUE if the channel has a volume control, FALSE otherwise
 */
gboolean
wp_audio_mixer_get_channel_volume (WpAudioMixer *self, WpAudioStream *stream,
    guint channel, gdouble *volume)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), FALSE);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), FALSE);
  g_return_val_if_fail (volume, FALSE);

  info = get_stream_info (self, stream);
  if (!info || channel >= info->volume.channels)
    return FALSE;

  *volume = volume_from_linear (info->volume.values[channel], self->scale);
  return TRUE;
}

/*!
 * \brief Sets the volume of a channel of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param channel the index of the channel
 * \param volume the volume
 * \returns the sequence number of the request (>= 0), or a negative errno;
 *    -ENOTSUP if the stream does not have the control
 */
gint
wp_audio_mixer_set_channel_volume (WpAudioMixer *self, WpAudioStream *stream,
    guint channel, gdouble volume)
{
  struct stream_info *info;
  struct volume v;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), -EINVAL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), -EINVAL);

  info = get_stream_info (self, stream);
  if (!info || channel >= info->volume.channels)
    return -ENOTSUP;

  v = info->volume;
  v.values[channel] = volume_to_linear (volume, self->scale);

  return set_prop (self, stream, info, "channelVolumes", volume_to_pod (&v));
}

/*!
 * \brief Gets the monitor volume of a channel of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param channel the index of the channel
 * \param volume (out): the monitor volume
 * \returns TRUE if the channel has a monitor volume control, FALSE otherwise
 */
gboolean
wp_audio_mixer_get_channel_monitor_volume (WpAudioMixer *self,
    WpAudioStream *stream, guint channel, gdouble *volume)
{
  struct stream_info *info;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), FALSE);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), FALSE);
  g_return_val_if_fail (volume, FALSE);

  info = get_stream_info (self, stream);
  if (!info || channel >= info->monitorVolume.channels)
    return FALSE;

  *volume = volume_from_linear (info->monitorVolume.values[channel],
      self->scale);
  return TRUE;
}

/*!
 * \brief Sets the monitor volume of a channel of a stream
 * \ingroup wpaudiomixer
 * \since 0.6.0
 * \param self the audio mixer
 * \param stream the audio stream
 * \param channel the index of the channel
 * \param volume the monitor volume
 * \returns the sequence number of the request (>= 0), or a negative errno;
 *    -ENOTSUP if the stream does not have the control
 */
gint
wp_audio_mixer_set_channel_monitor_volume (WpAudioMixer *self,
    WpAudioStream *stream, guint channel, gdouble volume)
{
  struct stream_info *info;
  struct volume v;

  g_return_val_if_fail (WP_IS_AUDIO_MIXER (self), -EINVAL);
  g_return_val_if_fail (WP_IS_AUDIO_STREAM (stream), -EINVAL);

  info = get_stream_info (self, stream);
  if (!info || channel >= info->monitorVolume.channels)
    return -ENOTSUP;

  v = info->monitorVolume;
  v.values[channel] = volume_to_linear (volume, self->scale);

  return set_prop (self, stream, info, "monitorVolumes", volume_to_pod (&v));
}
