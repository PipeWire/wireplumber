-- WirePlumber
--
-- Copyright © 2026 Collabora Ltd.
--
-- SPDX-License-Identifier: MIT
--
-- Keeps the ALSA capture PCM set in "api.alsa.dependency.path" open or running
-- while the node that has this property is running.

log = Log.open_topic ("s-node")

dependency_nodes = {}

-- Finds a node that already exists for the PCM, excluding the ones created here
function findExistingNode (source, path)
  local om = source:call ("get-object-manager", "node")
  return om:lookup {
    Constraint { "api.alsa.path", "=", path, type = "pw-global" },
    Constraint { "media.class", "is-present", type = "pw-global" },
  }
end

function createDependencyNode (node, path)
  local node_name = node.properties ["node.name"]
  return Node ("adapter", {
    ["factory.name"] = "api.alsa.pcm.source",
    ["api.alsa.path"] = path,
    ["node.name"] = string.format ("alsa_dependency.%s", node_name),
    ["node.always-process"] = true,
  })
end

function destroyDependencyNode (id)
  local dep = dependency_nodes[id]
  if dep ~= nil then
    dep:request_destroy ()
    dependency_nodes[id] = nil
  end
end

AsyncEventHook {
  name = "node/alsa-dependency",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "node-state-changed" },
      Constraint { "api.alsa.dependency.path", "is-present" },
    },
    EventInterest {
      Constraint { "event.type", "=", "node-removed" },
      Constraint { "api.alsa.dependency.path", "is-present" },
    },
  },
  steps = {
    start = {
      next = "none",
      execute = function (event, transition)
        local node = event:get_subject ()
        local id = node.properties ["object.id"]
        local path = node.properties ["api.alsa.dependency.path"]
        local new_state = event:get_properties ()["event.subject.new-state"]
        local running = (new_state == "running")

        -- If the dependency node already exists, just send the ParamBegin
        -- or ParamEnd commands depending on the state
        local existing = findExistingNode (event:get_source (), path)
        if existing ~= nil then
          existing:send_command (running and "ParamBegin" or "ParamEnd")
          transition:advance ()
          return
        end

        -- Otherwise, create or destroy the dependency node with the property
        -- "node.always-process" set to true depending on the state
        if running and dependency_nodes[id] == nil then
          local dep = createDependencyNode (node, path)
          dep:activate (Feature.Proxy.BOUND, function (_, e)
            if e ~= nil then
              transition:return_error ("failed to create dependency node for " ..
                  path .. ": " .. tostring (e))
              return
            end

            dependency_nodes[id] = dep
            transition:advance ()
          end)
        else
          if not running then
            destroyDependencyNode (id)
          end
          transition:advance ()
        end
      end
    },
  }
}:register ()
