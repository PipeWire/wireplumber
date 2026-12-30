-- WirePlumber
--
-- Copyright © 2025-2026 Phosh.mobi e.V.
--    @author Guido Günther <agx@sigxcpu.org>
--
-- SPDX-License-Identifier: MIT
--
-- Select the media role default volume

log = Log.open_topic("s-stream")

-- Modem calls that bypass PipeWire have no stream linked to the role's sink
-- but their volume can be adjusted via the sink of the voice call profile
function findVoiceCallStream (stream_om)
  return stream_om:lookup {
    type = "AudioStream",
    Constraint { "shape", "=", StreamShape.SINK, type = "gobject" },
    Constraint { "device.profile.name", "#", "Voice Call:*", type = "pw" },
  }
end

function findHighestPriorityRoleStream (stream_om, metadata_om)
  local best_role = nil
  local best_stream = nil
  local best_prio = 0
  local call_stream = findVoiceCallStream (stream_om)

  local default_role = Settings.get ("stream.default-media-role")
  if default_role then
    default_role = default_role:parse()
  end

  for stream in stream_om:iterate {
     type = "AudioStream",
     Constraint { "shape", "=", StreamShape.SINK, type = "gobject" },
     Constraint { "node.name", "#", "input.loopback.sink.role.*" },
  } do
     local stream_props = stream:get_properties ()
     local roles = stream_props["device.intended-roles"]
     local stream_name = stream_props ["node.name"]
     local prio = tonumber(stream_props ["policy.role-based.priority"])

     -- Use the stream that handles the default_role as fallback
     -- when no stream is in running state
     if best_role == nil and roles and default_role then
       local roles_table = Json.Raw(roles):parse()
       for i, v in ipairs (roles_table) do
         if default_role == v then
           best_role = stream_name
           best_stream = stream:get_port_group ()
           best_prio = prio
           break
         end
       end
     end

     -- Streams do not have a state, so the state of their node is used
     local node = stream:get_node ()
     local active = node and node.state == "running"
     local control = stream

     -- Treat a modem call like an active stream with that role
     if call_stream and roles then
       for i, v in ipairs (Json.Raw (roles):parse ()) do
         if v == "Communication" then
           active = true
           control = call_stream
           break
         end
       end
     end

     if active then
       if prio > best_prio then
         best_role = control:get_property ("node.name")
         best_stream = control:get_port_group ()
         best_prio = prio
       end
     end
  end

  log:info (string.format ("Volume control is on : '%s' (stream '%s'), prio %d",
      best_role, best_stream, best_prio))

  -- The volume control is given as the node name and port group of the stream
  local metadata = metadata_om:lookup {
    Constraint { "metadata.name", "=", "default" },
  }
  if metadata == nil then
    return
  end

  metadata:set (0, "current.role-based.volume.control", "Spa:String:JSON",
                Json.Object {
                  ["name"] = best_role,
                  ["stream"] = best_stream,
                }:to_string ())
end

SimpleEventHook {
  name = "stream/rescan-for-media-role-volume",
  interests = {
    EventInterest {
      Constraint  { "event.type", "=", "rescan-for-media-role-volume" }
    },
  },
  execute = function (event)
    local source = event:get_source ()
    local stream_om = source:call ("get-object-manager", "stream")
    local metadata_om = source:call ("get-object-manager", "metadata")
    findHighestPriorityRoleStream (stream_om, metadata_om)
  end
}:register ()

-- Track best volume control for media role based priorities
SimpleEventHook {
  name = "stream/find-media-role-default-volume",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "stream-added" },
      Constraint { "event.stream.type", "=", "audio" },
      Constraint { "shape", "=", StreamShape.SINK, type = "gobject" },
      Constraint { "node.name", "#", "input.loopback.sink.role.*" }
    },
    EventInterest {
      Constraint { "event.type", "=", "node-state-changed" },
      Constraint { "media.class", "=", "Audio/Sink" },
      Constraint { "node.name", "#", "input.loopback.sink.role.*" }
    },
    EventInterest {
      Constraint { "event.type", "c", "stream-added", "stream-removed" },
      Constraint { "event.stream.type", "=", "audio" },
      Constraint { "shape", "=", StreamShape.SINK, type = "gobject" },
      Constraint { "device.profile.name", "#", "Voice Call:*" }
    },
  },
  execute = function (event)
    local source = event:get_source ()
    source:call ("schedule-rescan", "media-role-volume")
  end
}:register ()
