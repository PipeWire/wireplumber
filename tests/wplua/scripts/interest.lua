-- Tests for Interests with associated and referenced objects.

local interest = Interest {
  type = "port",
  Constraint { "port.direction", "=", "in" },
  Associated { "node.id",
    Interest { type = "node", Constraint { "media.class", "=", "Audio/Sink" } } },
  Referenced { "link.input.port", Interest { type = "link" } },
}
assert (interest ~= nil)
assert (ObjectManager { interest } ~= nil)

-- malformed associations
assert (not pcall (Associated, { 42, Interest { type = "node" } }))
assert (not pcall (Associated, { "node.id", "node" }))
assert (not pcall (Referenced, { 42, Interest { type = "link" } }))
assert (not pcall (Referenced, { "link.input.port", "link" }))
assert (not pcall (Interest, { type = "port", { "node.id", "node" } }))
