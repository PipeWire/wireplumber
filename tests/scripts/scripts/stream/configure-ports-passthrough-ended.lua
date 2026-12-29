-- Tests that stream/configure-ports.lua restores the DSP ports of a target
-- once the passthrough stream that was linked to it is gone.

local tu = require ("test-utils")

Script.async_activation = true

tu.createStreamNode ("dual-capture", {
  ["node.name"] = "dual-sink",
  ["media.class"] = "Audio/Sink",
})

tu.waitUntil (function ()
  local sink = tu.streams ["dual-sink"]
  return sink and sink:get_ports_state () == AudioStreamPortsState.CONFIGURED
end, function ()
  local sink = tu.streams ["dual-sink"]
  local n_ports = sink:get_ports_count ()

  assert (not sink:is_exclusive ())
  assert (n_ports > 1)

  tu.createStreamNode ("encoded-playback", {
    ["node.name"] = "encoded-stream",
    ["target.object"] = "dual-sink",
  })

  tu.waitUntil (function ()
    local stream = tu.streams ["encoded-stream"]
    return stream and tu.getStreamLink (stream, sink) and
        sink:is_exclusive () and sink:get_ports_count () == 1
  end, function ()
    tu.streams ["encoded-stream"]:get_node ():request_destroy ()

    tu.waitUntil (function ()
      return not sink:is_exclusive () and
          sink:get_ports_state () == AudioStreamPortsState.CONFIGURED and
          sink:get_ports_count () == n_ports
    end, function ()
      Script:finish_activation ()
    end)
  end)
end)
