-- Tests that a stream whose node properties name a sink that is not the
-- default does not start following the default when that sink stands in for
-- the configured default while it is gone, e.g. while its node is recreated.

local tu = require ("test-utils")

Script.async_activation = true

started = false
removed = false
checked = false

tu.createDeviceNode ("default-device-node", "Audio/Sink")
tu.createDeviceNode ("defined-device-node", "Audio/Sink")

-- hook to create the stream node, once the device nodes are ready
SimpleEventHook {
  name = "stream-added@test-linking",
  after = "stream-added@test-utils-linking",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "stream-added" },
    },
  },
  execute = function (event)
    local stream = event:get_subject ()
    local name = stream:get_properties () ["node.name"]

    if tu.streamsReady () and name ~= "stream-node" then
      local props = {
        ["node.target"] = tu.streams ["defined-device-node"]:get_node_bound_id ()
      }
      tu.createStreamNode ("playback", props)
    end
  end
}:register ()

function isFollowing (stream)
  local node_id = stream:get_node_bound_id ()
  local port_group = stream:get_port_group ()
  if port_group == nil then
    return tu.default_metadata:find (node_id, "target.node") == "-1"
  end
  local value = tu.default_metadata:find (node_id,
      "target.stream." .. port_group)
  return value ~= nil and Json.Raw (value):parse () ["target.object"] == "-1"
end

SimpleEventHook {
  name = "linking/test-linking",
  after = "linking/create-stream-link",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "select-target" },
    },
  },
  execute = function (event)
    local stream = event:get_subject ()
    local target = event:get_data ("target")

    if started or stream:get_properties () ["node.name"] ~= "stream-node" or
        target == nil then
      return
    end
    started = true

    assert (target.properties ["node.name"] == "defined-device-node")

    -- remove the configured default, which makes the stream's target default
    removed = true
    tu.streams ["default-device-node"]:get_node ():request_destroy ()
  end
}:register ()

-- once a rescan has checked the stream with its target as the default,
-- the marker would have been written; the sync makes sure it has arrived
SimpleEventHook {
  name = "linking/test-stand-in",
  after = "linking/prepare-stream-link",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "select-target" },
    },
  },
  execute = function (event)
    local stream = event:get_subject ()

    if not removed or checked or
        stream:get_properties () ["node.name"] ~= "stream-node" then
      return
    end
    local default = Plugin.find ("default-streams-api"):call (
        "get-default-stream", "Audio/Sink")
    if default == nil or
        default.properties ["node.name"] ~= "defined-device-node" then
      return
    end
    checked = true

    local defined_target = tu.streams ["defined-device-node"]
    Core.sync (function ()
      assert (not isFollowing (stream))
      assert (tu.getStreamLink (stream, defined_target) ~= nil)
      Script:finish_activation ()
    end)
  end
}:register ()
