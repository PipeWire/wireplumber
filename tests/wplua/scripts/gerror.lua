Script.async_activation = true

local node = Node ("nonexistent-factory", {})
node:activate (Feature.Proxy.BOUND, function (_, e)
  assert (e ~= nil)
  -- G_IO_ERROR_NOT_FOUND, mapped from ENOENT
  assert (e.domain == "g-io-error-quark")
  assert (e.code == 1)
  assert (type (e.msg) == "string")
  assert (tostring (e) == e.msg)
  assert ("error: " .. e == "error: " .. e.msg)
  assert (e .. "!" == e.msg .. "!")
  assert (string.format ("%s", e) == e.msg)
  Script:finish_activation ()
end)
