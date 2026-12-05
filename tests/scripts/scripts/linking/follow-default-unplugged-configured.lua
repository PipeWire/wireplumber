-- Tests that a stream whose node properties name the default sink follows the
-- default when it is first linked, even when the configured default is another
-- sink that is not present, e.g. an unplugged headset.

local tu = require ("test-utils")

Script.async_activation = true

started = false

tu.default_metadata:set (0, "default.configured.audio.sink", "Spa:String:JSON",
    Json.Object { ["name"] = "unplugged-device-node" }:get_data ())
tu.createDeviceNode ("defined-device-node", "Audio/Sink")

-- hook to create the stream node, once the device node is ready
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

    local node_id = stream:get_node_bound_id ()
    local port_group = stream:get_port_group ()
    tu.waitUntil (function ()
      if port_group == nil then
        return tu.default_metadata:find (node_id, "target.node") == "-1"
      end
      local value = tu.default_metadata:find (node_id,
          "target.stream." .. port_group)
      return value ~= nil and
          Json.Raw (value):parse () ["target.object"] == "-1"
    end, function ()
      Script:finish_activation ()
    end)
  end
}:register ()
