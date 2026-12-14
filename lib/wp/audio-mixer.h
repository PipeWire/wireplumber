/* WirePlumber
 *
 * Copyright © 2021 Collabora Ltd.
 *    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef __WIREPLUMBER_AUDIO_MIXER_H__
#define __WIREPLUMBER_AUDIO_MIXER_H__

#include "plugin.h"
#include "stream.h"

G_BEGIN_DECLS

/*!
 * \brief The scale of the volumes that are set and returned by WpAudioMixer
 * \ingroup wpaudiomixer
 * \since 0.6.0
 */
typedef enum {
  /*! The volumes are linear, as PipeWire uses them */
  WP_AUDIO_MIXER_SCALE_LINEAR = 0,
  /*! The volumes are the cubic root of the linear ones, as PulseAudio
   * shows them */
  WP_AUDIO_MIXER_SCALE_CUBIC,
} WpAudioMixerScale;

/*!
 * \brief The WpAudioMixer GType
 * \ingroup wpaudiomixer
 * \since 0.6.0
 */
#define WP_TYPE_AUDIO_MIXER (wp_audio_mixer_get_type ())
WP_API
G_DECLARE_FINAL_TYPE (WpAudioMixer, wp_audio_mixer, WP, AUDIO_MIXER, WpPlugin)

WP_API
WpAudioMixerScale wp_audio_mixer_get_scale (WpAudioMixer *self);

WP_API
void wp_audio_mixer_set_scale (WpAudioMixer *self, WpAudioMixerScale scale);

WP_API
gboolean wp_audio_mixer_get_volume (WpAudioMixer *self, WpAudioStream *stream,
    gdouble *volume);

WP_API
gboolean wp_audio_mixer_set_volume (WpAudioMixer *self, WpAudioStream *stream,
    gdouble volume);

WP_API
gboolean wp_audio_mixer_get_mute (WpAudioMixer *self, WpAudioStream *stream,
    gboolean *mute);

WP_API
gboolean wp_audio_mixer_set_mute (WpAudioMixer *self, WpAudioStream *stream,
    gboolean mute);

WP_API
gboolean wp_audio_mixer_get_monitor_volume (WpAudioMixer *self,
    WpAudioStream *stream, gdouble *volume);

WP_API
gboolean wp_audio_mixer_set_monitor_volume (WpAudioMixer *self,
    WpAudioStream *stream, gdouble volume);

WP_API
gboolean wp_audio_mixer_get_monitor_mute (WpAudioMixer *self,
    WpAudioStream *stream, gboolean *mute);

WP_API
gboolean wp_audio_mixer_set_monitor_mute (WpAudioMixer *self,
    WpAudioStream *stream, gboolean mute);

WP_API
guint wp_audio_mixer_get_n_channels (WpAudioMixer *self, WpAudioStream *stream);

WP_API
const gchar * wp_audio_mixer_get_channel_name (WpAudioMixer *self,
    WpAudioStream *stream, guint channel);

WP_API
gboolean wp_audio_mixer_get_channel_volume (WpAudioMixer *self,
    WpAudioStream *stream, guint channel, gdouble *volume);

WP_API
gboolean wp_audio_mixer_set_channel_volume (WpAudioMixer *self,
    WpAudioStream *stream, guint channel, gdouble volume);

WP_API
gboolean wp_audio_mixer_get_channel_monitor_volume (WpAudioMixer *self,
    WpAudioStream *stream, guint channel, gdouble *volume);

WP_API
gboolean wp_audio_mixer_set_channel_monitor_volume (WpAudioMixer *self,
    WpAudioStream *stream, guint channel, gdouble volume);

G_END_DECLS

#endif
