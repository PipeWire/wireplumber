#!/usr/bin/wpexec
--
-- WirePlumber
--
-- Copyright © 2021 Collabora Ltd.
--    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
--
-- SPDX-License-Identifier: MIT
--

-- configure volumes to be printed in the cubic scale
-- this is also what the pulseaudio API shows
AudioMixer.set_scale("cubic")

local stream = DefaultStreams.get_stream("Audio/Sink")
if stream then
  print("volume: " .. tostring(AudioMixer.get_volume(stream)))
  print("mute: " .. tostring(AudioMixer.get_mute(stream)))

  -- and the volume of each channel
  for i = 0, AudioMixer.get_n_channels(stream) - 1 do
    print(string.format("channel %d (%s): %s", i,
        tostring(AudioMixer.get_channel_name(stream, i)),
        tostring(AudioMixer.get_channel_volume(stream, i))))
  end
end

Core.quit()
