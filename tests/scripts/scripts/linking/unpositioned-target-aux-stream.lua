-- Tests that a stream with AUX channels linked to a target with unpositioned
-- channels, such as a pro audio device, keeps its AUX channels, and that they
-- are linked to the AUX channels of the target with the same position.

local tu = require ("test-utils")

Script.async_activation = true

tu.createDeviceNode ("default-device-node", "Audio/Sink", {
  ["audio.channels"] = "4",
  ["audio.position"] = "[ AUX0 AUX1 AUX2 AUX3 ]",
})

local expected = {
  AUX0 = "AUX0",
  AUX1 = "AUX1",
  AUX2 = "AUX2",
  AUX3 = "AUX3",
}

-- The audio channel of every port of the stream, keyed by the port's bound id
local function portChannels (stream)
  local channels = {}

  for port in stream:iterate_ports () do
    channels [port ["bound-id"]] = port.properties ["audio.channel"]
  end

  return channels
end

local function checkLink (stream_link, stream, target)
  local stream_fmt = stream:get_ports_format ():parse ().properties
  assert (stream_fmt.channels == 6, string.format (
      "the stream has %d channels", stream_fmt.channels))
  for i, channel in ipairs (stream_fmt.position) do
    assert (channel == "AUX" .. (i - 1), string.format (
        "stream channel %d is %s", i, channel))
  end

  local out_channels = portChannels (stream)
  local in_channels = portChannels (target)
  local count = 0

  for link in stream_link:iterate_links () do
    local props = link.properties
    local out_channel = out_channels [tonumber (props ["link.output.port"])]
    local in_channel = in_channels [tonumber (props ["link.input.port"])]

    assert (expected [out_channel] == in_channel, string.format (
        "%s linked to %s", tostring (out_channel), tostring (in_channel)))
    count = count + 1
  end

  assert (count == 4, "expected 4 links, found " .. tostring (count))
end

-- hook to create the stream node, after the device node is ready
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
        ["test.audio.position"] = '[ "AUX0", "AUX1", "AUX2", "AUX3", "AUX4", "AUX5" ]',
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

    -- there is no target if the stream is already linked
    if stream:get_properties () ["node.name"] ~= "stream-node" or
        target == nil then
      return
    end

    assert (target.properties ["node.name"] == "default-device-node")
    local stream_link = tu.getStreamLink (stream, target)
    assert (stream_link ~= nil)

    checkLink (stream_link, stream, target)

    Script:finish_activation ()
  end
}:register ()
