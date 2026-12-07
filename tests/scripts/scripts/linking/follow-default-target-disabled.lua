-- Tests that a stream started with its target set to the default sink does
-- not follow the default when it sets node.follow-default-target to false.

local tu = require ("test-utils")

Script.async_activation = true

tu.createDeviceNode ("default-device-node", "Audio/Sink")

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
      tu.createStreamNode ("playback", {
        ["node.target"] = tu.streams ["default-device-node"]:get_node_bound_id (),
        ["node.follow-default-target"] = "false",
      })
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

    if stream:get_properties () ["node.name"] ~= "stream-node" then
      return
    end

    local target = tu.streams ["default-device-node"]
    assert (tu.getStreamLink (stream, target) ~= nil)

    -- the marker is written to the server, wait for it to come back
    local node_id = stream:get_node_bound_id ()
    local port_group = stream:get_port_group ()
    Core.sync (function ()
      if port_group == nil then
        assert (tu.default_metadata:find (node_id, "target.node") == nil)
      else
        assert (tu.default_metadata:find (node_id,
            "target.stream." .. port_group) == nil)
      end
      Script:finish_activation ()
    end)
  end
}:register ()
