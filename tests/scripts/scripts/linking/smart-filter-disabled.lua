-- Tests that a smart filter that gets disabled at runtime is unlinked from the
-- target it had picked, and that the client stream that was linked through it
-- is moved to the real sink.

local tu = require ("test-utils")
local stream_utils = require ("stream-utils")
local futils = require ("filter-utils")

Script.async_activation = true

filters_metadata = ImplMetadata ("filters")
filters_metadata:activate (Features.ALL, function (m, e)
  assert (e == nil, tostring (e))

  tu.createDeviceNode ("default-device-node", "Audio/Sink")
  tu.createDeviceNode ("filter-sink", "Audio/Sink", {
    ["node.link-group"] = "filter-group",
    ["filter.smart"] = "true",
    ["filter.smart.name"] = "test-filter",
  })
end)

filter_stream_created = false
client_stream_created = false

-- hook to create the stream side of the filter and then the client stream,
-- each one after the previously created nodes are ready
SimpleEventHook {
  name = "stream-added@test-linking",
  after = "stream-added@test-utils-linking",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "stream-added" },
    },
  },
  execute = function (event)
    if not tu.streamsReady () then
      return
    end

    if not filter_stream_created then
      filter_stream_created = true
      tu.createStreamNode ("playback", {
        ["node.name"] = "filter-stream",
        ["node.link-group"] = "filter-group",
      })
    elseif not client_stream_created then
      client_stream_created = true
      tu.createStreamNode ("playback", {
        ["node.name"] = "client-stream",
      })
    end
  end
}:register ()

disabled = false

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
    local stream_om = event:get_source ():call ("get-object-manager", "stream")

    if stream:get_properties () ["node.name"] ~= "client-stream" or disabled then
      return
    end

    local filter_stream = tu.streams ["filter-stream"]
    local filter_sink = tu.streams ["filter-sink"]
    local device_node = tu.streams ["default-device-node"]

    -- the two sides of the filter are peers, the client stream has no peer
    assert (stream_utils.get_filter_peer (filter_sink, stream_om) == filter_stream)
    assert (stream_utils.get_filter_peer (filter_stream, stream_om) == filter_sink)
    assert (stream_utils.get_filter_peer (stream, stream_om) == nil)
    assert (stream_utils.is_filter_stream (filter_sink, stream_om))
    assert (stream_utils.is_filter_stream (filter_stream, stream_om))
    assert (not stream_utils.is_filter_stream (stream, stream_om))
    assert (stream_utils.is_same_filter (filter_stream, filter_sink))
    assert (not stream_utils.is_same_filter (stream, filter_sink))

    -- the client stream goes through the filter
    assert (target == filter_sink)
    assert (tu.getStreamLink (stream, filter_sink) ~= nil)
    assert (tu.getStreamLink (filter_stream, device_node) ~= nil)

    disabled = true
    filters_metadata:set (filter_sink:get_node_bound_id (),
        "filter.smart.disabled", "Spa:String:JSON", "true")

    -- the filter is unlinked from the device node and the client stream is
    -- moved from the filter to the device node
    tu.waitUntil (function ()
      return tu.getStreamLink (filter_stream, device_node) == nil and
          tu.getStreamLink (stream, device_node) ~= nil and
          tu.getStreamLink (stream, filter_sink) == nil
    end, function ()
      local direction = filter_sink:get_direction ()
      local node_id = filter_sink:get_node_bound_id ()
      assert (futils.is_filter_smart (direction, filter_sink))

      filters_metadata:set (node_id, "filter.smart", "Spa:String:JSON", "false")
      tu.waitUntil (function ()
        return not futils.is_filter_smart (direction, filter_sink)
      end, function ()
        filters_metadata:set (node_id, "filter.smart", "Spa:String:JSON", "true")
        tu.waitUntil (function ()
          return futils.is_filter_smart (direction, filter_sink)
        end, function ()
          Script:finish_activation ()
        end)
      end)
    end)
  end
}:register ()
