-- WirePlumber
--
-- Copyright © 2025 Pauli Virtanen
--    @author Pauli Virtanen <pav@iki.fi>
--
-- SPDX-License-Identifier: MIT
--
-- Pause media player applications when (one of) their output
-- target(s) goes away.

dutils = require ("device-utils")

log = Log.open_topic ("s-linking.mpris")

mpris = Plugin.find ("mpris")

RESCAN_DELAY_MSEC = 1000
ROUTE_UNAVAILABLE_DELAY_MSEC = 1000

function initializeState ()
  -- Delaying rescan while pausing players
  pending_ops = 0
  need_rescan = false

  -- Pending pauses of unavailable routes: route_timeouts [key] = source
  route_timeouts = {}

  -- Links between nodes: links_in [in_node_id] = { out_node_id, ... }
  links_in = {}
  links_initialized = false

  -- Link nodes: link_nodes [link.id] = { in_node_id, out_node_id }
  link_nodes = {}

  -- Status
  script_active = false
end

-- Get nodes that are (indirectly) linked to the given node by link group
-- or links with input direction. Returns table { [node_id] = node, ... }
function getLinkedNodes (start_id, node_om)
  local groups = {}
  local link_groups = {}

  log:trace(string.format("start %d", start_id))

  -- construct groups based on node.link-group
  for node in node_om:iterate () do
    local id = node ["bound-id"]

    if groups [id] ~= nil then
      return
    end

    local link_group = node.properties ["node.link-group"]
    local group = nil

    -- join via link groups
    if link_group ~= nil then
      group = groups [link_groups [link_group]]
      link_groups [link_group] = id
    end
    if group == nil then
      group = {}
    end

    group [id] = node
    groups [id] = group
  end

  -- follow links
  local group = {}
  local active = { [start_id] = true }

  while true do
    local a_id = next(active)
    if a_id == nil then
      break
    end

    active [a_id] = nil

    local b_ids = links_in [a_id]
    if b_ids ~= nil then
      for b_id in pairs (b_ids) do
        if group [b_id] == nil and groups [b_id] ~= nil then
          for k, v in pairs (groups [b_id]) do
            if group [k] == nil then
              active [k] = true
              group [k] = v
              log:trace(string.format("node %d", k))
            end
          end
        end
      end
    end
  end

  return group
end

-- Track link status.
--
-- We need to know what state links were in just before a sink node is
-- removed. We rely here on the following facts:
--
-- * When node is removed existing links to it are removed by server synchronously
-- * Although it appears server notifies link removal *after* the node, use Core sync
--   to delay handling link removal after node removal, to be sure
-- * event_priority(node-removed, stream-removed) > event_priority(link-removed)
--   then ensures we first handle stream removal, then update links

function updateLink (in_id, out_id, remove)
  if links_in [in_id] == nil then
    links_in [in_id] = {}
  end
  if remove then
    links_in [in_id] [out_id] = nil
  else
    links_in [in_id] [out_id] = true
  end
end

function updateLinks (links_om)
  log:debug ("update links")
  for link in links_om:iterate () do
    local lprops = link.properties
    local in_id = tonumber (lprops ["link.input.node"])
    local out_id = tonumber (lprops ["link.output.node"])
    updateLink (in_id, out_id, false)
    link_nodes [link.id] = { in_id, out_id }
  end
end

function initializeLinks (source)
  if links_initialized then
    return
  end
  if source == nil then
    -- postpone to later
    return
  end

  local links_om = source:call ("get-object-manager", "link")
  updateLinks(links_om)
  links_initialized = true
end

link_hook = SimpleEventHook {
  name = "linking/pause-mpris@track-links",
  interests = {
    EventInterest {
      Constraint { "event.type", "c", "link-added", "link-removed" },
    },
  },
  execute = function (event)
    local link = event:get_subject ()
    local eprops = event:get_properties ()
    local source = event:get_source ()

    initializeLinks (source)

    local in_id
    local out_id
    local remove = false

    if eprops ["event.type"] == "link-added" then
      local lprops = link.properties
      in_id = tonumber (lprops ["link.input.node"])
      out_id = tonumber (lprops ["link.output.node"])
      link_nodes [link.id] = { in_id, out_id }
    elseif link_nodes [link.id] ~= nil then
      in_id = link_nodes [link.id] [1]
      out_id = link_nodes [link.id] [2]
      link_nodes [link.id] = nil
      remove = true
    end

    if in_id == nil or out_id == nil then
      return
    end

    Core.sync(function()
        updateLink (in_id, out_id, remove)
    end)
  end
}

-- Get the clients with streams linked to a node
function getLinkedClients (source, node_id)
  local stream_om = source:call ("get-object-manager", "stream")
  local node_om = source:call ("get-object-manager", "node")
  local node_group = getLinkedNodes (node_id, node_om)
  local client_ids = {}

  for output_stream in stream_om:iterate {
      type = "Stream",
      Constraint { "shape", "=", StreamShape.OUTPUT, type = "gobject" },
    } do
    if node_group [output_stream:get_node_bound_id ()] ~= nil then
      client_ids [output_stream:get_property ("client.id")] = true
    end
  end

  return client_ids
end

-- Pause the media players of clients that were linked to a node
function pausePlayers (source, client_ids, node_id, subject)
  local players = mpris:call ("get-players")
  if next(players) == nil then
    return
  end

  local client_om = source:call ("get-object-manager", "client")

  -- find players to handle
  local pause_players = {}

  for client_id in pairs (client_ids) do
    local client = client_om:lookup {
      Constraint { "bound-id", "=", client_id, type = "gobject" }
    }
    if not client then
      goto next
    end

    log:debug (subject, string.format ("node %d: was linked to client %s (%s pid %s)",
        node_id,
        tostring(client.properties ["application.name"]),
        tostring(client.properties ["application.id"]),
        tostring(client.properties ["application.process.id"])))

    for _, player in ipairs(players) do
      local match = false

      if client.properties ["pipewire.access.portal.app_id"] == nil and player ["flatpak-app-id"] == nil then
        -- assume non-flatpak apps serve audio from same or child process as MPRIS
        if player ["pid"] ~= nil then
          local keys = { "pipewire.sec.pid", "application.process.id" }
          for _, key in ipairs(keys) do
            local pid = tonumber (client.properties [key])
            if pid ~= nil and mpris:call ("match-pid", player ["pid"], pid) then
              log:debug (subject, string.format(".. match %s %u ~ %u", key, pid, player ["pid"]))
              match = true
            end
          end
        end
      elseif client.properties ["pipewire.access.portal.app_id"] == player ["flatpak-app-id"] then
        local instance_id = client.properties ["pipewire.access.portal.instance_id"]
        if instance_id == nil then
          -- Only new Pipewire versions have instance_id
          log:debug (subject, string.format(".. match pipewire.access.portal.app_id = %s", player ["flatpak-app-id"]))
          match = true
        elseif instance_id == player ["flatpak-instance-id"] then
          log:debug (subject, string.format(".. match pipewire.access.portal.app_id = %s instance_id = %s",
              player ["flatpak-app-id"], player ["flatpak-instance-id"]))
          match = true
        end
      end

      if match then
        pause_players [player ["name"]] = true
      end
    end

    ::next::
  end

  -- handle players
  for bus_name in pairs(pause_players) do
    log:info (subject, string.format("node %d: pausing linked media player %s",
        node_id, bus_name))

    local op = mpris:call ("pause", bus_name)
    if op ["result"] == 0 then
      log:debug ("pause pending")
      pending_ops = pending_ops + 1
      op:connect("notify::result", function (op, pspec)
          if pending_ops > 0 then
            pending_ops = pending_ops - 1
          end
          log:debug (string.format("pause completed, res = %d, %d remaining",
              op ["result"], pending_ops))
          if pending_ops == 0 and need_rescan then
            -- Some players respond to DBus before actually pausing output,
            -- so add also a small delay
            Core.timeout_add(RESCAN_DELAY_MSEC, function()
                log:debug ("continue rescan")
                source:call ("push-event", "rescan-for-linking", nil, nil)
            end)
          end
      end)
    end
  end
end

-- Pause media applications associated with the streams linked to a sink to be removed
pause_hook = SimpleEventHook {
  name = "linking/pause-mpris",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "stream-removed" },
      Constraint { "kind", "=", StreamKind.TARGET, type = "gobject" },
      Constraint { "direction", "=", Direction.INPUT, type = "gobject" },
    },
  },
  execute = function (event)
    local stream = event:get_subject ()
    local source = event:get_source ()
    local device_om = source:call ("get-object-manager", "device")
    -- A removed node is already unbound when its stream-removed event is
    -- dispatched, so get_node_bound_id() does not return its id anymore
    local node_id = tonumber (stream:get_property ("object.id"))

    -- Streams are also removed when the EnumPortConfig param of their node
    -- changes
    if stream:get_node_bound_id () == node_id then
      return
    end

    -- Do not pause if the device is still present and its active profile has
    -- an output, as a profile switch will replace the removed node with a new one
    local device_id = stream:get_property ("device.id")
    local device = device_id and device_om:lookup {
      Constraint { "bound-id", "=", device_id, type = "gobject" }
    }
    local profile = device and dutils.get_active_profile (device)
    if profile and dutils.profile_has_route (device, profile.index, "Output") then
      log:debug (stream, string.format (
          "stream:%d (node:%d) removed but its device still has an output: not pausing",
          stream.id, node_id))
      return
    end

    pausePlayers (source, getLinkedClients (source, node_id), node_id, stream)
  end
}

-- Pause media applications playing to an output route that became
-- unavailable, e.g. an unplugged headphone jack or a cable.
route_hook = SimpleEventHook {
  name = "linking/pause-mpris-unavailable-route",
  after = "device/select-route",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "device-params-changed" },
      Constraint { "event.subject.param-id", "=", "EnumRoute" },
    },
  },
  execute = function (event)
    local device = event:get_subject ()
    local source = event:get_source ()
    local node_om = source:call ("get-object-manager", "node")
    local dev_info = dutils:get_device_info (device)
    if not dev_info then
      return
    end

    for _, ri in pairs (dev_info.route_infos) do
      local key = device.properties ["object.serial"] .. ":" .. ri.index
      if ri.available ~= ri.prev_available and route_timeouts [key] then
        route_timeouts [key]:destroy ()
        route_timeouts [key] = nil
      end

      if ri.direction == "Output" and ri.active and
          ri.prev_available == "yes" and ri.available == "no" then
        log:debug (device, "route " .. ri.name .. " became unavailable")
        local linked = {}
        for _, card_device in ipairs (ri.devices) do
          for node in node_om:iterate {
              Constraint { "device.id", "=", tostring (device ["bound-id"]) },
              Constraint { "card.profile.device", "=", tostring (card_device), type = "pw" },
            } do
            linked [node ["bound-id"]] = getLinkedClients (source, node ["bound-id"])
          end
        end
        -- Ignore short drops, like when another HDMI port is plugged
        route_timeouts [key] = Core.timeout_add (ROUTE_UNAVAILABLE_DELAY_MSEC, function ()
          route_timeouts [key] = nil
          local now = dutils.find_route_info (dev_info, ri, false)
          if now and now.available == "no" then
            for node_id, client_ids in pairs (linked) do
              pausePlayers (source, client_ids, node_id, device)
            end
          end
          return false
        end)
      end
    end
  end
}

-- Do not perform rescans while we are pausing media players
rescan_hook = SimpleEventHook {
  name = "linking/pause-mpris-disable-rescan",
  before = "linking/rescan",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "rescan-for-linking" },
    },
  },
  execute = function (event)
    if pending_ops > 0 then
      log:info ("rescan disabled, wait for pending operations")
      need_rescan = true
      event:stop_processing ()
    else
      need_rescan = false
    end
  end
}


function updateEnabled (source)
  local enable = Settings.get_boolean ("linking.pause-playback")

  log:debug (string.format ("enabled: %s", tostring(enable)))

  if enable and not script_active then
    initializeState ()
    initializeLinks (source)
    link_hook:register ()
    pause_hook:register ()
    route_hook:register ()
    rescan_hook:register ()
    script_active = true
  elseif not enable and script_active then
    link_hook:remove ()
    pause_hook:remove ()
    route_hook:remove ()
    rescan_hook:remove ()
    for _, timeout in pairs (route_timeouts) do
      timeout:destroy ()
    end
    if need_rescan then
      source:call ("push-event", "rescan-for-linking", nil, nil)
    end
    initializeState ()
  end
end

SimpleEventHook {
  name = "linking/toggle-pause-mpris-on-setting-changed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "setting-changed" },
      Constraint { "event.subject.key", "=", "linking.pause-playback" },
    },
  },
  execute = function (event)
    updateEnabled (event:get_source ())
  end
}:register ()

updateEnabled (Plugin.find ("standard-event-source"))
