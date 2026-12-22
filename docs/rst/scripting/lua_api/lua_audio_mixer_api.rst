.. _lua_audio_mixer_api:

Audio Mixer
===========

The ``AudioMixer`` API gets and sets the volume and mute controls of audio
:ref:`Streams <lua_streams_api>`. If the node of a stream belongs to a device
with routes, the controls of the active route of that node are used, so that
they are saved by the device. Otherwise the "Props" param of the stream is
used.

This binds the :ref:`WpAudioMixer <audio_mixer_api>` C API. All the functions
are static; the underlying ``WpAudioMixer`` object is looked up automatically.
The getters return nil, and the setters return a negative errno, if the ``audio-mixer``
component is not loaded or the stream does not have the control.

If the PipeWire server rejects a request, the "error" signal is emitted with the
sequence number that the setter returned, on the device if the controls of a
route are used, or on the node of the stream otherwise.

All the functions take an ``AudioStream``; passing any other stream raises an
error. Channels are referred to by their index, starting from 0, in the order
of the channel map of the stream.

Scale
-----

.. function:: AudioMixer.get_scale()

   Binds :c:func:`wp_audio_mixer_get_scale`

   :returns: the scale of the volumes, "linear" or "cubic"
   :rtype: string

.. function:: AudioMixer.set_scale(scale)

   Binds :c:func:`wp_audio_mixer_set_scale`

   Sets the scale of the volumes that are given to and returned by all the
   other functions. "linear" is the scale that PipeWire uses and the default;
   "cubic" is the one that PulseAudio shows.

   :param string scale: "linear" or "cubic"

Volume and mute
---------------

.. function:: AudioMixer.get_volume(stream)

   Binds :c:func:`wp_audio_mixer_get_volume`

   :param stream: the audio stream
   :returns: the volume of the first channel
   :rtype: number

.. function:: AudioMixer.set_volume(stream, volume)

   Binds :c:func:`wp_audio_mixer_set_volume`

   Sets the volume of all the channels.

   :param stream: the audio stream
   :param number volume: the volume
   :returns: the sequence number of the request, or a negative errno if an
      error occurred
   :rtype: integer

.. function:: AudioMixer.get_mute(stream)

   Binds :c:func:`wp_audio_mixer_get_mute`

   :param stream: the audio stream
   :returns: whether the stream is muted
   :rtype: boolean

.. function:: AudioMixer.set_mute(stream, mute)

   Binds :c:func:`wp_audio_mixer_set_mute`

   :param stream: the audio stream
   :param boolean mute: whether to mute the stream
   :returns: the sequence number of the request, or a negative errno if an
      error occurred
   :rtype: integer

.. function:: AudioMixer.get_monitor_volume(stream)

   Binds :c:func:`wp_audio_mixer_get_monitor_volume`

   :param stream: the audio stream
   :returns: the monitor volume of the first channel
   :rtype: number

.. function:: AudioMixer.set_monitor_volume(stream, volume)

   Binds :c:func:`wp_audio_mixer_set_monitor_volume`

   Sets the monitor volume of all the channels.

   :param stream: the audio stream
   :param number volume: the monitor volume
   :returns: the sequence number of the request, or a negative errno if an
      error occurred
   :rtype: integer

.. function:: AudioMixer.get_monitor_mute(stream)

   Binds :c:func:`wp_audio_mixer_get_monitor_mute`

   :param stream: the audio stream
   :returns: whether the monitor is muted
   :rtype: boolean

.. function:: AudioMixer.set_monitor_mute(stream, mute)

   Binds :c:func:`wp_audio_mixer_set_monitor_mute`

   :param stream: the audio stream
   :param boolean mute: whether to mute the monitor
   :returns: the sequence number of the request, or a negative errno if an
      error occurred
   :rtype: integer

Channels
--------

.. function:: AudioMixer.get_n_channels(stream)

   Binds :c:func:`wp_audio_mixer_get_n_channels`

   :param stream: the audio stream
   :returns: the number of channels with a volume control
   :rtype: integer

.. function:: AudioMixer.get_channel_name(stream, channel)

   Binds :c:func:`wp_audio_mixer_get_channel_name`

   :param stream: the audio stream
   :param integer channel: the index of the channel
   :returns: the short name of the channel position, such as "FL"
   :rtype: string

.. function:: AudioMixer.get_channel_volume(stream, channel)

   Binds :c:func:`wp_audio_mixer_get_channel_volume`

   :param stream: the audio stream
   :param integer channel: the index of the channel
   :returns: the volume of the channel
   :rtype: number

.. function:: AudioMixer.set_channel_volume(stream, channel, volume)

   Binds :c:func:`wp_audio_mixer_set_channel_volume`

   :param stream: the audio stream
   :param integer channel: the index of the channel
   :param number volume: the volume
   :returns: the sequence number of the request, or a negative errno if an
      error occurred
   :rtype: integer

.. function:: AudioMixer.get_channel_monitor_volume(stream, channel)

   Binds :c:func:`wp_audio_mixer_get_channel_monitor_volume`

   :param stream: the audio stream
   :param integer channel: the index of the channel
   :returns: the monitor volume of the channel
   :rtype: number

.. function:: AudioMixer.set_channel_monitor_volume(stream, channel, volume)

   Binds :c:func:`wp_audio_mixer_set_channel_monitor_volume`

   :param stream: the audio stream
   :param integer channel: the index of the channel
   :param number volume: the monitor volume
   :returns: the sequence number of the request, or a negative errno if an
      error occurred
   :rtype: integer
