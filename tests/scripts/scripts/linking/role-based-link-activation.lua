-- Tests that the links to a role-based target are activated, including the
-- link of the newest stream, which is the priority one.

local tu = require ("test-utils")

Script.async_activation = true

tu.createDeviceNode ("default-device-node", "Audio/Sink", {
  ["policy.role-based.target"] = "true",
})

function isLinkActive (name)
  local stream = tu.streams [name]
  if stream == nil then
    return false
  end
  local link = tu.getStreamLink (stream, tu.streams ["default-device-node"])
  return link ~= nil and link:get_active_features () ~= 0
end

-- hook to create the streams, after the device node is ready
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
    if stream:get_properties () ["node.name"] ~= "default-device-node" then
      return
    end

    -- a single stream must not need another one to become active
    tu.createStreamNode ("playback", { ["node.name"] = "first-stream" })
    tu.waitUntil (function ()
      return isLinkActive ("first-stream")
    end, function ()
      tu.createStreamNode ("playback", { ["node.name"] = "second-stream" })
      tu.waitUntil (function ()
        return isLinkActive ("first-stream") and isLinkActive ("second-stream")
      end, function ()
        Script:finish_activation ()
      end)
    end)
  end
}:register ()
