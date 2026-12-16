function rulesFromJson (json)
  local rules = Rules ()
  for _, rule in ipairs (json:parse (1)) do
    rules:add_json_rule (Json.Raw (rule))
  end
  return rules
end

rules_json_str = [[
[
  {
    matches = [
      {
        device.name = "~alsa_card.*"
      }
    ]
    actions = {
      update-props = {
        api.alsa.use-acp = true
        api.acp.auto-port = false
      }
    }
  }
  {
    matches = [
      {
        node.name = "alsa_output.0.my-alsa-device"
      }
    ]
    actions = {
      update-props = {
        audio.rate = 96000
        node.description = "My ALSA Node"
        media.class = null
      }
    }
  }
]
]]
rules = rulesFromJson (Json.Raw (rules_json_str))

match_props = { ["device.name"] = "unmatched-device-name" }
ret_props = rules:get_updated_properties (match_props)
assert (ret_props["device.name"] == match_props["device.name"])

match_props = { ["device.name"] = "alsa_card_0.my-alsa-device" }
ret_props = rules:get_updated_properties (match_props)
assert (ret_props["device.name"] == "alsa_card_0.my-alsa-device")
assert (ret_props["api.alsa.use-acp"] == "true")
assert (ret_props["api.acp.auto-port"] == "false")

match_props = { ["node.name"] = "alsa_output.0.my-alsa-device" }
ret_props = rules:get_updated_properties (match_props)
assert (ret_props["node.name"] == "alsa_output.0.my-alsa-device")
assert (ret_props["audio.rate"] == "96000")
assert (ret_props["node.description"] == "My ALSA Node")
assert (ret_props["media.class"] == nil)

match_props = Properties {
  ["node.name"] = "alsa_output.0.my-alsa-device",
  ["media.class"] = "Audio/Sink",
  ["audio.rate"] = "48000",
  ["node.description"] = "Test",
}
ret_props = rules:get_updated_properties (match_props)
-- the given properties are not modified
assert (match_props["audio.rate"] == "48000")
assert (match_props["media.class"] == "Audio/Sink")
assert (ret_props["node.name"] == "alsa_output.0.my-alsa-device")
assert (ret_props["audio.rate"] == "96000")
assert (ret_props["node.description"] == "My ALSA Node")
assert (ret_props["media.class"] == nil)

rules_json_str = [[
[
  {
    matches = [
      {
        device.name = "~alsa_card.*"
      }
    ]
    actions = {
      update-props = {
        api.acp.auto-port = false
      }
      set-answer = 42
    }
  }
  {
    matches = [
      {
        test.error = true
      }
    ]
    actions = {
      generate-error = "test.error is true"
    }
  }
  {
    matches = [
      {
        device.name = "alsa_card.1"
      }
    ]
    actions = {
      set-description = "My ALSA Device"
    }
  }
]
]]
rules = rulesFromJson (Json.Raw (rules_json_str))

function match_rules_callback (action, value)
  if action == "update-props" then
    local updates = value:parse ()
    for k,v in pairs (updates) do
      match_props[k] = tostring (v)
    end
  elseif action == "set-answer" then
    local v = value:parse ()
    match_props["answer.universe"] = tostring (v)
  elseif action == "generate-error" then
    local err = value:parse ()
    return false, tostring (err)
  elseif action == "set-description" then
    local str = value:parse ()
    match_props["device.description"] = tostring (str)
  end

  return true
end

match_props = {
  ["device.name"] = "alsa_card.1",
  ["test.error"] = "false",
}
ret, err = rules:match_properties (match_props, match_rules_callback)
assert (ret == true)
assert (err == nil)
assert (match_props["device.name"] == "alsa_card.1")
assert (match_props["api.acp.auto-port"] == "false")
assert (match_props["answer.universe"] == "42")
assert (match_props["device.description"] == "My ALSA Device")

match_props = {
  ["device.name"] = "alsa_card.1",
  ["test.error"] = "true",
}
ret, err = rules:match_properties (match_props, match_rules_callback)
assert (ret == false)
assert (err.msg == "test.error is true")
assert (match_props["device.name"] == "alsa_card.1")
assert (match_props["api.acp.auto-port"] == "false")
assert (match_props["answer.universe"] == "42")
assert (match_props["device.description"] == nil)

-- a table can be passed too, and match objects that need an object never match
rules = rulesFromJson (Json.Raw ([[
[
  {
    matches = [
      { @gobject.bound-id = 1 }
      { node.name = "~^test-" }
    ]
    actions = { update-props = { node.matched = true } }
  }
]
]]))
ret_props = rules:get_updated_properties ({ ["node.name"] = "test-node" })
assert (ret_props["node.matched"] == "true")

-- rules can be added one by one, and removed
rules = Rules ()
local id_a = rules:add_rule (
    Interest { type = "properties",
      Constraint { "node.name", "=", "test-node", type = "wp" } },
    Json.Object { ["update-props"] = Json.Object { a = 1 } })
local id_b = rules:add_json_rule (Json.Raw (
    "{ matches = [ { node.name = test-node } ] "
    .. "actions = { update-props = { b = 1 } } }"))
assert (id_b ~= 0xffffffff and id_a ~= id_b)
assert (rules:add_json_rule (Json.Raw ("{ matches = [] }")) == 0xffffffff)

ret_props = rules:get_updated_properties ({ ["node.name"] = "test-node" })
assert (ret_props["a"] == "1")
assert (ret_props["b"] == "1")

rules:remove_rule (id_a)
ret_props = rules:get_updated_properties ({ ["node.name"] = "test-node" })
assert (ret_props["a"] == nil)
assert (ret_props["b"] == "1")

-- the type and the GObject properties of an optional object are matched too
rules = rulesFromJson (Json.Raw ([[
[
  { matches = [ { @type = rules, node.name = test-node } ]
    actions = { update-props = { a = 1 } } }
  { matches = [ { @type = node, node.name = test-node } ]
    actions = { update-props = { b = 1 } } }
]
]]))
local object = Rules ()
ret_props = rules:get_updated_object_properties (object,
    { ["node.name"] = "test-node" })
assert (ret_props["a"] == "1")
assert (ret_props["b"] == nil)

ret_props = rules:get_updated_properties ({ ["node.name"] = "test-node" })
assert (ret_props["a"] == nil)
assert (ret_props["b"] == nil)

local actions = {}
assert (rules:match_object (object, { ["node.name"] = "test-node" },
    function (action, value)
      table.insert (actions, value:to_string ())
      return true
    end))
assert (#actions == 1)
assert (actions[1] == "{ a = 1 }")

-- without extra properties, the ones of the object are matched; a Rules object
-- has none, so only its type matches
rules = rulesFromJson (Json.Raw ([[
[
  { matches = [ { @type = rules } ] actions = { update-props = { a = 1 } } }
  { matches = [ { node.name = test-node } ]
    actions = { update-props = { b = 1 } } }
]
]]))
ret_props = rules:get_updated_object_properties (object)
assert (ret_props["a"] == "1")
assert (ret_props["b"] == nil)

actions = {}
assert (rules:match_object (object, function (action, value)
  table.insert (actions, value:to_string ())
  return true
end))
assert (#actions == 1)
