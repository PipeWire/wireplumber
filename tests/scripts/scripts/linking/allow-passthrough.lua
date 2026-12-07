-- Tests that with linking.allow-passthrough a passthrough stream
-- unlinks streams already linked to its target, and that this stream is
-- linked again once the passthrough stream is gone.
--

local tu = require ("test-utils")

Script.async_activation = true

local passthrough_done = false

tu.setSetting ("linking.allow-passthrough", "true", function ()
  tu.createStreamNode ("dual-capture", {
    ["node.name"] = "dual-sink",
    ["media.class"] = "Audio/Sink",
  })
end)

-- hook to create the raw stream, after the sink is ready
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
    if tu.streamsReady () and
        stream:get_properties () ["node.name"] == "dual-sink" then
      tu.createStreamNode ("playback", {
        ["node.name"] = "raw-stream",
        ["target.object"] = "dual-sink",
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
    local target = event:get_data ("target")
    local name = stream:get_properties () ["node.name"]

    if name == "raw-stream" and target ~= nil then
      assert (target.properties ["node.name"] == "dual-sink")
      assert (tu.getStreamLink (stream, target) ~= nil)

      if passthrough_done then
        -- linked again after the passthrough stream is gone
        Script:finish_activation ()
      elseif tu.streams ["encoded-stream"] == nil then
        tu.createStreamNode ("encoded-playback", {
          ["node.name"] = "encoded-stream",
          ["target.object"] = "dual-sink",
        })
      end
    elseif name == "encoded-stream" and target ~= nil then
      assert (target.properties ["node.name"] == "dual-sink")
      assert (tu.getStreamLink (stream, target) ~= nil)
      assert (StreamLinkManager.get_peers_count (
          tu.streams ["raw-stream"]) == 0)

      passthrough_done = true
      stream:get_node ():request_destroy ()
    end
  end
}:register ()
