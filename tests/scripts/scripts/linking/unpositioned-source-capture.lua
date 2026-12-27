-- Tests that a capture stream linked to a source with unpositioned channels,
-- such as a pro audio device, uses mono, linked to the first AUX channel of
-- the source only.

local tu = require ("test-utils")

Script.async_activation = true

-- a null sink, whose monitor ports are its outputs, as audiotestsrc does not
-- take the channel positions
tu.createDeviceNode ("default-device-node", "Audio/Source", {
  ["factory.name"] = "support.null-audio-sink",
  ["audio.channels"] = "4",
  ["audio.position"] = "[ AUX0 AUX1 AUX2 AUX3 ]",
})

local expected = {
  AUX0 = "MONO",
}

-- The audio channel of every port of the stream, keyed by the port's bound id
local function portChannels (stream)
  local channels = {}

  for port in stream:iterate_ports () do
    channels [port ["bound-id"]] = port.properties ["audio.channel"]
  end

  return channels
end

-- The same, for the monitor ports of the stream
local function monitorPortChannels (stream)
  local channels = {}

  for port in stream:iterate_monitor_ports () do
    channels [port ["bound-id"]] = port.properties ["audio.channel"]
  end

  return channels
end

local function checkLink (stream_link, stream, target)
  local stream_fmt = stream:get_ports_format ():parse ().properties
  assert (stream_fmt.channels == 1, string.format (
      "the stream has %d channels", stream_fmt.channels))

  local out_channels = monitorPortChannels (target)
  local in_channels = portChannels (stream)
  local count = 0

  for link in stream_link:iterate_links () do
    local props = link.properties
    local out_channel = out_channels [tonumber (props ["link.output.port"])]
    local in_channel = in_channels [tonumber (props ["link.input.port"])]

    assert (expected [out_channel] == in_channel, string.format (
        "%s linked to %s", tostring (out_channel), tostring (in_channel)))
    count = count + 1
  end

  assert (count == 1, "expected 1 link, found " .. tostring (count))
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
      tu.createStreamNode ("capture", {
        ["test.audio.position"] = '[ "FL", "FR" ]',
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
