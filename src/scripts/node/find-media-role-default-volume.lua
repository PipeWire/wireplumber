-- WirePlumber
--
-- Copyright © 2025-2026 Phosh.mobi e.V.
--    @author Guido Günther <agx@sigxcpu.org>
--
-- SPDX-License-Identifier: MIT
--
-- Select the media role default volume

log = Log.open_topic("s-node")

local cutils = require ("common-utils")

-- Modem calls that bypass PipeWire have no stream linked to the role's sink
-- but their volume can be adjusted via the sink of the voice call profile
function findVoiceCallNode (node_om)
  return node_om:lookup {
    type = "node",
    Constraint { "media.class", "=", "Audio/Sink" },
    Constraint { "device.profile.name", "#", "Voice Call:*", type = "pw" },
  }
end

function findHighestPriorityRoleNode (node_om)
  local best_role = nil
  local best_prio = 0
  local call_node = findVoiceCallNode (node_om)

  local default_role = Settings.get ("node.stream.default-media-role")
  if default_role then
    default_role = default_role:parse()
  end

  for ni in node_om:iterate {
     type = "node",
     Constraint { "media.class", "=", "Audio/Sink" },
     Constraint { "node.name", "#", "input.loopback.sink.role.*" },
  } do
     local ni_props = ni.properties
     local roles = ni_props["device.intended-roles"]
     local node_name = ni_props ["node.name"]
     local prio = tonumber(ni_props ["policy.role-based.priority"])

     -- Use the node that handles the default_role as fallback
     -- when no node is in running state
     if best_role == nil and roles and default_role then
       local roles_table = Json.Raw(roles):parse()
       for i, v in ipairs (roles_table) do
         if default_role == v then
           best_role = node_name
           best_prio = prio
           break
         end
       end
     end

     local active = ni.state == "running"
     local control = ni

     -- Treat a modem call like an active stream with that role
     if call_node and roles then
       for i, v in ipairs (Json.Raw (roles):parse ()) do
         if v == "Communication" then
           active = true
           control = call_node
           break
         end
       end
     end

     if active then
       if prio > best_prio then
         best_role = control.properties ["node.name"]
         best_prio = prio
       end
     end
  end

  log:info (string.format ("Volume control is on : '%s', prio %d", best_role, best_prio))
  local metadata = cutils.get_default_metadata_object ()
  if metadata == nil then
    return
  end

  metadata:set (0, "current.role-based.volume.control", "Spa:String:JSON",
                Json.Object { ["name"] = best_role }:to_string ())
end

SimpleEventHook {
  name = "node/rescan-for-media-role-volume",
  interests = {
    EventInterest {
      Constraint  { "event.type", "=", "rescan-for-media-role-volume" }
    },
  },
  execute = function (event)
    local source = event:get_source ()
    local node_om = source:call ("get-object-manager", "node")
    findHighestPriorityRoleNode (node_om)
  end
}:register ()

-- Track best volume control for media role based priorities
SimpleEventHook {
  name = "node/find-media-role-default-volume",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "node-added" },
      Constraint { "media.class", "=", "Audio/Sink" },
      Constraint { "node.name", "#", "input.loopback.sink.role.*" }
    },
    EventInterest {
      Constraint { "event.type", "=", "node-state-changed" },
      Constraint { "media.class", "=", "Audio/Sink" },
      Constraint { "node.name", "#", "input.loopback.sink.role.*" }
    },
    EventInterest {
      Constraint { "event.type", "c", "node-added", "node-removed" },
      Constraint { "media.class", "=", "Audio/Sink" },
      Constraint { "device.profile.name", "#", "Voice Call:*" }
    },
  },
  execute = function (event)
    local source = event:get_source ()
    local node_om = source:call ("get-object-manager", "node")
    source:call ("schedule-rescan", "media-role-volume")
  end
}:register ()
