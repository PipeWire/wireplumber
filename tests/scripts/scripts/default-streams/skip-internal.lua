-- Tests that streams with an internal media class are never selected as the
-- default, even if they have the highest priority.

local tu = require ("test-utils")

Script.async_activation = true

done = false

tu.createDeviceNode ("public-sink-node", "Audio/Sink",
    { ["priority.session"] = "100" })
tu.createDeviceNode ("internal-sink-node", "Audio/Sink/Internal", {
  ["factory.name"] = "support.null-audio-sink",
  ["priority.session"] = "2000",
})

SimpleEventHook {
  name = "test-default-streams/skip-internal",
  after = "default-streams/find-best-default-stream",
  before = "default-streams/apply-default-stream",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "select-default-stream" },
      Constraint { "default-stream.type", "=", "audio.sink" },
    },
  },
  execute = function (event)
    if done or not tu.streamsReady () then
      return
    end

    local selected = event:get_data ("selected-stream")
    assert (selected ~= nil)
    assert (selected:get_property ("node.name") == "public-sink-node")
    done = true
    Script:finish_activation ()
  end
}:register ()
