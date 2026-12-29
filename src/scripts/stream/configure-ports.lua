-- WirePlumber
--
-- Copyright © 2026 The WirePlumber project contributors
--    @author Julian Bouzas <julian.bouzas@collabora.com>
--
-- SPDX-License-Identifier: MIT

stream_utils = require ("stream-utils")

log = Log.open_topic ("s-stream")

function reconfigureAudioStreams (source)
  local stream_links_om = source:call ("get-object-manager", "stream-link")
  local streams_om = source:call ("get-object-manager", "stream")
  local linked = {}

  log:info ("reconfiguring the audio streams after a settings change")

  -- a linked stream is reconfigured through its stream link: both ends of a
  -- link have to agree on one port configuration, and the link is what decides
  -- which one that is
  for stream_link in stream_links_om:iterate {
      type = "AudioStreamLink",
  } do
    if stream_link:reconfigure_ports () then
      local output = stream_link:get_output_stream ()
      local input = stream_link:get_input_stream ()

      log:info (stream_link, string.format (
          "configuring the link between stream:%d and stream:%d",
          output.id, input.id))

      linked [output.id] = true
      linked [input.id] = true
    end
  end

  for stream in streams_om:iterate {
      type = "AudioStream",
  } do
    -- streams that we have not configured yet keep the port configuration
    -- the node came up with, until they are linked
    if stream:get_ports_state () ~= AudioStreamPortsState.UNCONFIGURED and
        not linked [stream.id] then
      local stream_id = stream.id
      local node_id = stream:get_node_bound_id ()
      local stream_props = stream:get_properties ()

      log:info (stream, string.format ("configuring stream:%d (node:%d): %s",
          stream_id, node_id, tostring (stream_props["node.name"])))

      stream:configure_ports_with_props ()
    end
  end
end

SimpleEventHook {
  name = "stream/configure-ports-on-setting-changed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "setting-changed" },
      Constraint { "event.subject.key", "#", "stream.features.audio.*" },
    },
  },
  execute = function (event)
    reconfigureAudioStreams (event:get_source ())
  end
}:register ()

-- Configures the ports of new audio streams that are not linked right away
-- (targets, non-autoconnect and dont-remix streams), since a node with no
-- port configuration can't run. Already configured streams are left alone.
SimpleEventHook {
  name = "stream/configure-ports-on-stream-added",
  before = "linking/stream-added-immediate",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "stream-added" },
    },
  },
  execute = function (event)
    local stream = event:get_subject ()

    if not Interest { type = "AudioStream" }:matches (stream) or
        stream:get_ports_state () ~= AudioStreamPortsState.UNCONFIGURED then
      return
    end

    local stream_props = stream:get_properties ()
    if stream:get_kind () ~= StreamKind.TARGET and
        stream_utils.get_boolean_property (stream_props, "autoconnect") and
        not stream_props:get_boolean ("stream.dont-remix") then
      return
    end

    log:info (stream, string.format (
        "configuring the ports of new stream:%d (node:%d): %s", stream.id,
        stream:get_node_bound_id (), tostring (stream_props ["node.name"])))

    stream:configure_ports_with_props ()
  end
}:register ()

-- Takes a target out of passthrough when its last stream link is removed, so
-- that links not made by us find its DSP ports again.
SimpleEventHook {
  name = "stream/configure-ports-on-stream-link-removed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "stream-link-removed" },
    },
  },
  execute = function (event)
    local stream_link = event:get_subject ()
    local output = stream_link:get_output_stream ()
    local input = stream_link:get_input_stream ()

    for _, stream in pairs { output, input } do
      -- the stream may be gone while this event was queued
      if Interest { type = "AudioStream" }:matches (stream) and
          (stream:get_active_features () & Feature.Stream.ACTIVE) ~= 0 and
          stream:get_kind () == StreamKind.TARGET and
          stream:is_exclusive () and
          StreamLinkManager.get_peers_count (stream) == 0 then
        local stream_props = stream:get_properties ()

        log:info (stream, string.format (
            "restoring the ports of stream:%d (node:%d) after passthrough: %s",
            stream.id, stream:get_node_bound_id (),
            tostring (stream_props ["node.name"])))

        stream:configure_ports_with_props ()
      end
    end
  end
}:register ()
