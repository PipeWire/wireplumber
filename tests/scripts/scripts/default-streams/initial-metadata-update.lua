-- check if default keys are restored correctly by the default-streams hooks on
-- bootup.

-- First we create a bunch of devices and update the default.configured.* keys
-- in other words select the default device.
-- then reload the metadata plugin which recreates the default metadata.
-- default-streams/* scripts are supposed to restore the previously selected
-- default device and stream.

local tu = require ("test-utils")

Script.async_activation = true

tu.createDeviceNode ("audio-sink-device-node", "Audio/Sink")
tu.createDeviceNode ("audio-source-device-node", "Audio/Source")
tu.createDeviceNode ("video-source-device-node", "Video/Source")

-- create second pair of devices just to make the test case better
tu.createDeviceNode ("audio-sink-device-node-1", "Audio/Sink")
tu.createDeviceNode ("audio-source-device-node-1", "Audio/Source")
tu.createDeviceNode ("video-source-device-node-1", "Video/Source")

local device_match_count = 0

local expected_values_table = {
  ["default.configured.audio.sink"] = "audio-sink-device-node",
  ["default.configured.audio.source"] = "audio-source-device-node",
  ["default.configured.video.source"] = "video-source-device-node",
  ["audio-sink-device-node"] = "default.configured.audio.sink",
  ["audio-source-device-node"] = "default.configured.audio.source",
  ["video-source-device-node"] = "default.configured.video.source",
}

-- restart the metadata only after the default-streams state has stored all
-- the keys, as their pending events are dropped with the metadata
local stored_count = 0

function keyStored ()
  stored_count = stored_count + 1
  if stored_count == 3 then
    tu.restartPlugin ("script:metadata.lua")
    device_match_count = 0
  end
end

SimpleEventHook {
  name = "node/test-default-streams",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "node-added" },
      Constraint { "node.name", "c", "audio-sink-device-node",
          "audio-source-device-node", "video-source-device-node" },
    },
  },
  execute = function (event)
    local node = event:get_subject ()
    local name = node.properties ["node.name"]
    local key = expected_values_table [name]

    device_match_count = device_match_count + 1

    local value =
        Json.Object { ["name"] = name, ["stream"] = "test-group" }:to_string ()

    -- an unchanged key is already stored and emits no metadata-changed
    if tu.default_metadata:find (0, key) == value then
      keyStored ()
    else
      tu.default_metadata:set (0, key, "Spa:String:JSON", value)
    end
  end
}:register ()

SimpleEventHook {
  name = "test-default-streams/restart-metadata",
  after = "default-streams/store-configured-default-streams",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "metadata-changed" },
      Constraint { "metadata.name", "=", "default" },
      Constraint { "event.subject.key", "c", "default.configured.audio.sink",
          "default.configured.audio.source", "default.configured.video.source"
      },
    },
  },
  execute = function (event)
    keyStored ()
  end
}:register ()

-- the restored keys come back from PipeWire after the metadata is added
SimpleEventHook {
  name = "test-default-streams/metadata-restored",
  after = "test-default-streams/restart-metadata",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "metadata-changed" },
      Constraint { "metadata.name", "=", "default" },
      Constraint { "event.subject.key", "c", "default.configured.audio.sink",
          "default.configured.audio.source", "default.configured.video.source"
      },
    },
  },
  execute = function (event)
    local metadata = event:get_subject ()

    if stored_count <= 3 then
      return
    end

    device_match_count = 0
    for k, v in pairs (expected_values_table) do
      local obj = metadata:find (0, k)
      if obj then
        local value = Json.Raw (obj):parse ()
        if value.name == v and value.stream == "test-group" then
          device_match_count = device_match_count + 1
        end
      end
    end

    if device_match_count == 3 then
      Script:finish_activation ()
    end

  end
}:register ()
