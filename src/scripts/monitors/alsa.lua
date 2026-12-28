-- WirePlumber
--
-- Copyright © 2021 Collabora Ltd.
--    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
--
-- SPDX-License-Identifier: MIT

SPLIT_PCM_PARENT_OFFSET = 256
SPLIT_PCM_OFFSET = 512

cutils = require ("common-utils")
log = Log.open_topic ("s-monitors")

config = {}
config.reserve_device = Core.test_feature ("monitor.alsa.reserve-device")
config.properties = Conf.get_section_as_properties ("monitor.alsa.properties")
config.rules = cutils.load_rules_from_section ("monitor.alsa.rules")

-- unique device/node name tables
device_names_table = nil
node_names_table = nil
-- graphics card descriptions: desc = gpu_descs_table[device_name]
gpu_descs_table = nil

-- SPA ids to node names: name = id_name_table[device_id][node_id]
id_name_table = nil
-- Keep enumeration properties while device activation is still pending.
device_properties_table = nil
-- nodes still being created: node = pending_nodes_table["device_id:node_id"]
pending_nodes_table = nil

-- node error recovery state: recovery = device_recovery_table[device_name]
RECOVERY_MAX_ATTEMPTS = 3
RECOVERY_DELAY_MSEC = 1000
-- recovery attempts are reset if the device runs this long without errors
RECOVERY_RESET_USEC = 60 * 1000000
device_recovery_table = {}

function nonempty(str)
  return str ~= "" and str or nil
end

function applyDefaultDeviceProperties (properties)
  properties["api.alsa.use-acp"] = true
  properties["api.acp.auto-profile"] = false
  properties["api.acp.auto-port"] = false
  properties["api.dbus.ReserveDevice1.Priority"] = -20
  properties["api.alsa.split-enable"] = true
end

function isHdmiProfile (profile)
  return profile:find("^hdmi%-") or profile:find("HDMI%d?: ")
end

function hdmiProductName (profile, properties, dev_props)
  local name = nonempty(properties["hdmi.product.name"]) or
      nonempty(properties["alsa.name"])
  if isHdmiProfile(profile) and name and
      not name:find("HDMI") and
      name ~= nonempty(dev_props["device.description"]) and
      name ~= properties["device.profile.description"] then
    return name
  end
end

function channelSuffix (profile, properties)
  if not profile:find("HDMI%d?: ") and
      not nonempty(properties["device.route.description"]) then
    return ""
  end

  local channels = tonumber(properties["audio.channels"])
  if not channels then
    return ""
  end

  -- %s is the channel mapping, so in practice mostly either "5.1" or "7.1"
  local encoder = properties["iec958.encoder"]
  local stereo, surround
  if encoder == "ac3" then
    stereo = I18n.gettext("AC-3 Stereo")
    surround = I18n.gettext("AC-3 %s Surround")
  elseif encoder == "dts" then
    stereo = I18n.gettext("DTS Stereo")
    surround = I18n.gettext("DTS %s Surround")
  else
    stereo = I18n.gettext("Stereo")
    surround = I18n.gettext("%s Surround")
  end

  if channels == 1 then
    return " (" .. I18n.gettext("Mono") .. ")"
  elseif channels == 2 then
    return " (" .. stereo .. ")"
  end

  -- There can be more than one subwoofer
  local _, lfe = (properties["audio.position"] or ""):gsub("LFE", "")
  local layout = (channels - lfe) .. "." .. lfe
  return " (" .. string.format(surround, layout) .. ")"
end

function buildNodeDescription (dev_props, properties, dev, subdev,
    profile, profile_desc)
  local desc = nonempty(dev_props["device.description"]) or "unknown"
  local name = nonempty(properties["api.alsa.pcm.name"]) or
               nonempty(properties["api.alsa.pcm.id"]) or dev

  -- ACP sets this on HDMI and encoder nodes, where it is more useful
  profile_desc = nonempty(properties["device.route.description"]) or
      profile_desc
  if profile_desc then
    desc = desc .. " " .. profile_desc

    -- Include the product name in description if HDMI node for better UX
    local product = hdmiProductName(profile, properties, dev_props)
    if product then
      desc = desc .. " [" .. product .. "]"
    end
    -- UCM device descriptions and ACP port descriptions lack channels
    desc = desc .. channelSuffix(profile, properties)
  elseif subdev ~= "0" then
    desc = desc .. " (" .. name .. " " .. subdev .. ")"
  elseif dev ~= "0" then
    desc = desc .. " (" .. name .. ")"
  end

  -- also sanitize description, replace ':' with ' '
  return (desc:gsub("(:)", " "))
end

function createSplitPCMHWNode(dev_props, properties)
  local skip_keys = {
    "api.alsa.split.position", "card.profile.device", "device.profile.description",
    "device.profile.name"
  }
  local props = {}

  for k, v in pairs(properties) do
    props[k] = v
  end
  for _, k in pairs(skip_keys) do
    props[k] = nil
  end

  -- create the underlying hidden ALSA node
  props["node.name"] = props["api.alsa.split.name"]
  props["node.description"] = string.format("%s %s", dev_props["device.description"],
        props["api.alsa.path"]:gsub("^[^,]*[,:]", ""))
  if props["api.alsa.pcm.stream"] == "capture" then
    props["media.class"] = "Audio/Source/Internal"
  else
    props["media.class"] = "Audio/Sink/Internal"
  end
  props["api.alsa.use-chmap"] = false
  props["api.alsa.split.parent"] = true
  props["audio.position"] = props["api.alsa.split.hw-position"]
  local channels = Json.Raw (props["api.alsa.split.hw-position"]):parse ()
  props["audio.channels"] = tostring(#channels)

  props = config.rules:get_updated_properties (props)

  if cutils.parseBool (props ["node.disabled"]) then
    log:notice ("ALSA node " .. props ["node.name"] .. " disabled")
    return nil
  end

  return Node("adapter", props)
end

function createSplitPCMLoopback(parent, id, obj_type, factory, properties)
  local skip_keys = {
    -- not suitable for loopback
    "audio.rate",
    "clock.quantum-limit",
    "factory.name",
    "node.driver",
    "node.pause-on-idle",
    "node.want-driver",
    "port.group",
    "priority.driver",
    "resample.disable",
    "resample.prefill",
  }
  local args
  local props = {}

  props["node.virtual"] = false

  for k, v in pairs(properties) do
    props[k] = v
  end
  for _, k in pairs(skip_keys) do
    props[k] = nil
  end

  local split_props = {
    ["node.name"] = properties["node.name"] .. ".split",
    ["node.description"] = string.format(I18n.gettext("Split %s"), properties["node.description"]),
    ["audio.position"] = properties["api.alsa.split.position"],
    ["stream.dont-remix"] = true,
    ["node.passive"] = true,
    ["node.dont-fallback"] = true,
    ["node.linger"] = true,
    ["state.restore-props"] = false,
    ["target.object"] = properties["api.alsa.split.name"],
  }

  if properties["api.alsa.pcm.stream"] == "playback" then
    props["media.class"] = "Audio/Sink"
    split_props["media.class"] = "Stream/Output/Audio/Internal"
    args = Json.Object {
      ["capture.props"] = Json.Object (props),
      ["playback.props"] = Json.Object (split_props),
    }
  else
    props["media.class"] = "Audio/Source"
    split_props["media.class"] = "Stream/Input/Audio/Internal"
    args = Json.Object {
      ["playback.props"] = Json.Object (props),
      ["capture.props"] = Json.Object (split_props),
    }
  end

  return LocalModule("libpipewire-module-loopback", args:get_data(), {})
end

devices_om = ObjectManager {
  Interest {
    type = "device",
  }
}

split_nodes_om = ObjectManager {
  Interest {
    type = "node",
    Constraint { "api.alsa.split.position", "+", type = "pw" },
  }
}

split_nodes_om:connect ("object-added", function(_, node)
    -- Connect ObjectConfig events to the right node
    if not monitor then
      return
    end

    local interest = Interest {
      type = "device",
      Constraint { "object.id", "=", node.properties["device.id"] }
    }
    log:info("Split PCM node found: " .. tostring (node["bound-id"]))

    for device in devices_om:iterate (interest) do
      local device_id = device.properties["spa.object.id"]
      if not device_id then
        goto next_device
      end

      local spa_device = monitor:get_managed_object (tonumber (device_id))
      if not spa_device then
        goto next_device
      end

      local id = node.properties["card.profile.device"]
      if id ~= nil then
        log:info(".. assign to device: " .. tostring (device["bound-id"]) .. " node " .. tostring (id))
        spa_device:store_managed_object (id, node)
      end

      ::next_device::
    end
end)

function monitorNodeError (node)
  node:connect("state-changed", function (n, old_state, new_state)
    if new_state == "error" and old_state ~= "error" then
      local node_name = n:get_property ("node.name")
      local dev_id = n:get_property ("device.id")
      local curr_profile_index = nil

      log:info ("Error received on ALSA node " .. node_name)

      -- Find the device for this node
      local device = devices_om:lookup {
          Constraint { "bound-id", "=", dev_id, type = "gobject" }
      }
      if device == nil then
        log:warning ("Could not find ALSA device for node " .. node_name)
        return
      end

      local dev_name = device:get_property ("device.name")
      if not cutils.parseBool (device:get_property ("device.recover-on-error")) then
        log:info ("Recovery not enabled on ALSA device " .. dev_name)
        return
      end

      -- Get current profile
      for p in device:iterate_params ("Profile") do
        local curr_profile = cutils.parseParam (p, "Profile")
        curr_profile_index = curr_profile.index
        break
      end
      if curr_profile_index == nil then
        log:warning ("Could not get current profile on ALSA device "
            .. dev_name)
        return
      end

      local recovery = device_recovery_table[dev_name]
      if recovery == nil then
        recovery = { attempts = 0, pending = false, last_usec = 0 }
        device_recovery_table[dev_name] = recovery
      end

      -- Closing the device re-opens all its nodes, so make sure errors from the
      -- other nodes of the same device are ignored if a recovery is pending.
      if recovery.pending then
        log:info ("Recovery already in progress on ALSA device " .. dev_name)
        return
      end

      -- Only count errors that happen shortly after the last recovery, so that
      -- sporadic errors on long-running devices are always recovered.
      local now = GLib.get_monotonic_time ()
      if recovery.attempts > 0 and
          now - recovery.last_usec > RECOVERY_RESET_USEC then
        log:info ("ALSA device " .. dev_name ..
            " ran without errors since the last recovery, resetting attempts")
        recovery.attempts = 0
      end

      if recovery.attempts >= RECOVERY_MAX_ATTEMPTS then
        recovery.last_usec = now
        log:warning ("ALSA device " .. dev_name .. " still failing after " ..
            tostring (recovery.attempts) .. " recovery attempts, giving up")
        return
      end

      recovery.attempts = recovery.attempts + 1
      recovery.pending = true
      recovery.last_usec = now

      -- Close the ALSA device by setting the profile to Off
      local param_off = Pod.Object {
        "Spa:Pod:Object:Param:Profile", "Profile",
        index = 0,
      }
      device:set_param ("Profile", param_off)
      log:info ("Profile set to Off on ALSA device " .. dev_name ..
          " (recovery attempt " .. tostring (recovery.attempts) .. ")")

      -- Re-open the ALSA device by restoring the profile after a delay
      Core.timeout_add (RECOVERY_DELAY_MSEC, function ()
        recovery.pending = false

        -- The device may have been removed or re-created in the meantime
        local d = devices_om:lookup {
            Constraint { "bound-id", "=", dev_id, type = "gobject" }
        }
        if d == nil or d:get_property ("device.name") ~= dev_name then
          log:info ("ALSA device " .. dev_name ..
              " is gone, not restoring its profile")
          return
        end

        local param_curr = Pod.Object {
          "Spa:Pod:Object:Param:Profile", "Profile",
          index = curr_profile_index,
        }
        d:set_param ("Profile", param_curr)
        log:info ("Restored profile on ALSA device " .. dev_name)
      end)

    end
  end)
end

function createNode(parent, id, obj_type, factory, properties)
  local dev_props = parent.properties
  local parent_id = tonumber(dev_props["spa.object.id"])

  local pending_key = parent_id .. ":" .. id

    -- remove a node that is still being created because we are replacing it
  if pending_nodes_table[pending_key] ~= nil then
    removeNode(parent, id)
  end

  -- set the device id and spa factory name; REQUIRED, do not change
  properties["device.id"] = parent["bound-id"]
  properties["factory.name"] = factory

  -- set the default pause-on-idle setting
  properties["node.pause-on-idle"] = false

  -- try to negotiate the max amount of channels
  if dev_props["api.alsa.use-acp"] ~= "true" then
    properties["audio.channels"] = properties["audio.channels"] or "64"
  end

  local dev = properties["api.alsa.pcm.device"]
              or properties["alsa.device"] or "0"
  local subdev = properties["api.alsa.pcm.subdevice"]
                 or properties["alsa.subdevice"] or "0"
  local stream = properties["api.alsa.pcm.stream"] or "unknown"
  local profile = properties["device.profile.name"]
                  or (stream .. "." .. dev .. "." .. subdev)
  local profile_desc = properties["device.profile.description"]

  -- set priority
  if not properties["priority.driver"] then
    local priority = (dev == "0") and 1000 or 744
    if stream == "capture" then
      priority = priority + 1000
    end

    priority = priority - (tonumber(dev) * 16) - tonumber(subdev)

    if profile:find("^pro%-") then
      priority = priority + 500
    elseif profile:find("^analog%-") then
      priority = priority + 9
    elseif profile:find("^iec958%-") then
      priority = priority + 8
    elseif profile:find("^HiFi.+: sink$") then
      -- UCM playback profiles are named "<verb>: <device>: sink" and never
      -- match the ACP prefixes above; give the conventional HiFi verb the
      -- analog bonus so codec outputs win over e.g. HDMI fallback sinks
      priority = priority + 9
    end

    if dev_props["device.bus"] == "usb" then
      priority = priority + 100
    end

    properties["priority.driver"] = priority
    properties["priority.session"] = priority
  end

  -- ensure the node has a media class
  if not properties["media.class"] then
    if stream == "capture" then
      properties["media.class"] = "Audio/Source"
    else
      properties["media.class"] = "Audio/Sink"
    end
  end

  -- ensure the node has a name
  if not properties["node.name"] then
    local name =
        (stream == "capture" and "alsa_input" or "alsa_output")
        .. "." ..
        (dev_props["device.name"]:gsub("^alsa_card%.(.+)", "%1") or
         dev_props["device.name"] or
         "unnamed-device")
         .. "." ..
         profile

    -- sanitize name
    name = name:gsub("([^%w_%-%.])", "_")

    properties["node.name"] = name

    log:info ("Creating node " .. name)

    -- deduplicate nodes with the same name
    for counter = 2, 99, 1 do
      if node_names_table[properties["node.name"]] ~= true then
        break
      end
      properties["node.name"] = name .. "." .. counter
      log:info ("deduplicating node name -> " .. properties["node.name"])
    end
  else
    log:info ("Creating node " .. properties["node.name"])
  end

  -- and a nick
  local nick = nonempty(properties["node.nick"])
      or nonempty(properties["hdmi.product.name"])
      or nonempty(properties["api.alsa.pcm.name"])
      or nonempty(properties["alsa.name"])
      or nonempty(profile_desc)
      or dev_props["device.nick"]
  if nick == "USB Audio" then
    nick = dev_props["device.nick"]
  end
  -- also sanitize nick, replace ':' with ' '
  properties["node.nick"] = nick:gsub("(:)", " ")

  -- ensure the node has a description
  local own_description
  if not properties["node.description"] then
    own_description = buildNodeDescription (dev_props, properties,
        dev, subdev, profile, profile_desc)
    properties["node.description"] = own_description
  end

  -- add api.alsa.card.* and alsa.* properties for rule matching purposes
  for k, v in pairs(dev_props) do
    if k:find("^api%.alsa%.card%..*") or k:find("^alsa%..*") then
      properties[k] = v
    end
  end

  -- add device form-factor property for rule matching purposes
  local dev_form_factor = dev_props["device.form-factor"]
  if dev_form_factor ~= nil then
    properties["device.form-factor"] = dev_form_factor
  end

  -- add cpu.vm.name for rule matching purposes
  local vm_type = Core.get_vm_type()
  if nonempty(vm_type) then
    properties["cpu.vm.name"] = vm_type
  end

  -- apply properties from rules defined in JSON .conf file
  local orig_properties = {}
  for k, v in pairs(properties) do
    orig_properties[k] = v
  end
  properties = config.rules:get_updated_properties (properties)

  -- rules may have changed the description or what it is built from
  if properties["node.description"] == own_description then
    properties["node.description"] = buildNodeDescription (dev_props,
        properties, dev, subdev, profile, profile_desc)
  end

  if cutils.parseBool (properties ["node.disabled"]) then
    log:notice ("ALSA node " .. properties["node.name"] .. " disabled")
    return
  end

  node_names_table[properties["node.name"]] = true
  id_name_table[parent_id][id] = properties["node.name"]

  -- handle split HW node
  if properties["api.alsa.split.position"] ~= nil then
    local split_hw_node_name = string.format("%s.%s",
      (stream == "capture" and "alsa_input" or "alsa_output"),
      properties["api.alsa.path"]:gsub("([:,])", "_"))
    properties["api.alsa.split.name"] = split_hw_node_name
    orig_properties["api.alsa.split.name"] = split_hw_node_name

    if not node_names_table [split_hw_node_name] then
      log:info ("Create ALSA SplitPCM HW node " .. split_hw_node_name)

      local node = createSplitPCMHWNode(dev_props, orig_properties)
      if node ~= nil then
        local split_pending_key = parent_id .. ":" .. (SPLIT_PCM_PARENT_OFFSET + id)
        pending_nodes_table[split_pending_key] = node
        parent:set_managed_pending(SPLIT_PCM_PARENT_OFFSET + id)
        node:activate(Features.ALL, function (n, err)
          -- the node was removed while being created
          if pending_nodes_table[split_pending_key] ~= node then
            if not err then
              n:request_destroy()
            end
            return
          end
          pending_nodes_table[split_pending_key] = nil
          if err then
            log:warning ("Failed to create ALSA SplitPCM HW node " ..
                split_hw_node_name .. ": " .. tostring(err))
            parent:store_managed_object(SPLIT_PCM_PARENT_OFFSET + id, nil)
          else
            monitorNodeError (n)
            parent:store_managed_object(SPLIT_PCM_PARENT_OFFSET + id, n)
          end
        end)

        node_names_table[split_hw_node_name] = true
        id_name_table[parent_id][SPLIT_PCM_PARENT_OFFSET + id] = split_hw_node_name
      end
    end

    -- create split PCM node
    log:info ("Create ALSA SplitPCM split node " .. properties["node.name"])

    local loopback = createSplitPCMLoopback (parent, id, obj_type, factory, properties)
    parent:store_managed_object(SPLIT_PCM_OFFSET + id, loopback)
    parent:set_managed_pending(id)
    loopback:activate(Feature.LocalModule.LOADED, function (m, err)
      if err then
        log:warning ("Failed to create ALSA SplitPCM split node " ..
            tostring (properties["node.name"]) .. ": " .. tostring(err))
        if parent:get_managed_object(SPLIT_PCM_OFFSET + id) == m then
          parent:store_managed_object(SPLIT_PCM_OFFSET + id, nil)
        end
      end
    end)
    return
  end

  -- create the node
  local node = Node("adapter", properties)
  pending_nodes_table[pending_key] = node
  parent:set_managed_pending(id)
  node:activate(Features.ALL, function (n, err)
      -- the node was replaced or removed while being created
      if pending_nodes_table[pending_key] ~= node then
        if not err then
          n:request_destroy()
        end
        return
      end
      pending_nodes_table[pending_key] = nil
      if err then
        log:warning ("Failed to create ALSA node " ..
            tostring (properties["node.name"]) .. ": " .. tostring(err))
        parent:store_managed_object(id, nil)
      else
        monitorNodeError (n)
        parent:store_managed_object(id, n)
      end
  end)
end

function removeNode(parent, id)
  local parent_id = tonumber(parent.properties["spa.object.id"])
  local ids = {id, SPLIT_PCM_PARENT_OFFSET + id, SPLIT_PCM_OFFSET + id}
  local node_names = id_name_table[parent_id]

  for _, j in pairs(ids) do
    local node_name = node_names[j]

    pending_nodes_table[parent_id .. ":" .. j] = nil
    parent:store_managed_object(j, nil)

    if node_name ~= nil then
      log:info ("Removing node " .. node_name)
      node_names_table[node_name] = nil
      node_names[j] = nil
    end
  end
end

function createDevice(parent, id, factory, properties)
  local node_names = {}
  id_name_table[id] = node_names
  properties["spa.object.id"] = id
  local device = SpaDevice(factory, properties)
  if device then
    device:connect("create-object", function (...)
      if id_name_table[id] == node_names then
        createNode(...)
      end
    end)
    device:connect("object-removed", function (...)
      if id_name_table[id] == node_names then
        removeNode(...)
      end
    end)
    parent:set_managed_pending(id)
    device:activate(Features.ALL, function (d, err)
      -- Removal or replacement may precede the activation callback.
      if id_name_table[id] ~= node_names then
        d:deactivate(Features.ALL)
        return
      end
      if err then
        log:warning ("Failed to create ALSA device " ..
            tostring (properties["device.name"]) .. ": " .. tostring(err))
        parent:store_managed_object(id, nil)
      else
        parent:store_managed_object(id, d)
      end
    end)
  else
    log:warning ("Failed to create '" .. factory .. "' device")
  end
end

function removeDevice(parent, id)
  if id_name_table[id] ~= nil then
    for _, node_name in pairs(id_name_table[id]) do
      log:info ("Release " .. node_name)
      node_names_table[node_name] = nil
    end
    id_name_table[id] = nil
  end

  -- nodes still being created are destroyed when their activation completes
  for key in pairs(pending_nodes_table) do
    if key:find("^" .. id .. ":") then
      pending_nodes_table[key] = nil
    end
  end
end

function prepareDevice(parent, id, obj_type, factory, properties)
  -- ensure the device has an appropriate name
  local name = "alsa_card." ..
    (properties["device.name"] or
     properties["device.bus-id"] or
     properties["device.bus-path"] or
     tostring(id)):gsub("([^%w_%-%.])", "_")

  properties["device.name"] = name

  -- deduplicate devices with the same name
  for counter = 2, 99, 1 do
    if device_names_table[properties["device.name"]] ~= true then
      device_names_table[properties["device.name"]] = true
      break
    end
    properties["device.name"] = name .. "." .. counter
  end

  -- ensure the device has a description
  if not properties["device.description"] then
    local d = nil
    local f = properties["device.form-factor"]
    local c = properties["device.class"]
    local n = properties["api.alsa.card.name"]
    local gpu_vendors = {
      ["0x10de"] = "NVIDIA",
      ["0x1002"] = "AMD",
      ["0x8086"] = "Intel",
    }

    if n == "Loopback" then
      d = I18n.gettext("Loopback")
    elseif f == "internal" then
      d = I18n.gettext("Built-in Audio")
    elseif c == "modem" then
      d = I18n.gettext("Modem")
    elseif f == "gpu" or f == "external-gpu" then
      local vendor = gpu_vendors[properties["device.vendor.id"]] or
          properties["device.vendor.name"]
      if f == "external-gpu" then
        d = vendor and
            string.format (I18n.gettext ("%s External Graphics Card"), vendor)
            or I18n.gettext ("External Graphics Card")
      else
        d = vendor and string.format (I18n.gettext ("%s Graphics Card"), vendor)
            or I18n.gettext ("Graphics Card")
      end

      -- number cards of the same vendor, starting with the second one
      local used = {}
      for _, desc in pairs (gpu_descs_table) do
        used[desc] = true
      end
      local base = d
      for counter = 2, 99, 1 do
        if not used[d] then
          break
        end
        d = base .. " " .. counter
      end
      gpu_descs_table[properties["device.name"]] = d
    end

    d = d or properties["device.product.name"]
          or properties["api.alsa.card.name"]
          or properties["alsa.card_name"]
          or "Unknown device"
    properties["device.description"] = d
  end

  -- ensure the device has a nick
  properties["device.nick"] =
      properties["device.nick"] or
      properties["api.alsa.card.name"] or
      properties["alsa.card_name"]

  -- set the icon name
  if not properties["device.icon-name"] then
    local icon = nil
    local icon_map = {
      -- form factor -> icon
      ["microphone"] = "audio-input-microphone",
      ["webcam"] = "camera-web",
      ["handset"] = "phone",
      ["portable"] = "multimedia-player",
      ["tv"] = "video-display",
      ["headset"] = "audio-headset",
      ["headphone"] = "audio-headphones",
      ["speaker"] = "audio-speakers",
      ["hands-free"] = "audio-handsfree",
    }
    local f = properties["device.form-factor"]
    local c = properties["device.class"]
    local b = properties["device.bus"]

    icon = icon_map[f] or ((c == "modem") and "modem") or "audio-card"
    properties["device.icon-name"] = icon .. "-analog" .. (b and ("-" .. b) or "")
  end

  -- apply properties from rules defined in JSON .conf file
  applyDefaultDeviceProperties (properties)
  properties = config.rules:get_updated_properties (properties)

  if cutils.parseBool (properties ["device.disabled"]) then
    log:notice ("ALSA card/device " .. properties ["device.name"] .. " disabled")
    device_names_table [properties ["device.name"]] = nil
    gpu_descs_table [properties ["device.name"]] = nil
    return
  end

  -- override the device factory to use ACP
  if cutils.parseBool (properties ["api.alsa.use-acp"]) then
    log:info("Enabling the use of ACP on " .. properties["device.name"])
    factory = "api.alsa.acp.device"
  end

  -- use HDMI channel detection if enabled in settings
  if Settings.get_boolean ("monitor.alsa.autodetect-hdmi-channels") then
    properties["api.acp.use-eld-channels"] = true
  end

  device_properties_table[id] = properties

  -- use device reservation, if available
  if rd_plugin and properties["api.alsa.card"] then
    local rd_name = "Audio" .. properties["api.alsa.card"]
    local rd = rd_plugin:call("create-reservation",
        rd_name,
        cutils.get_application_name (),
        properties["device.name"],
        properties["api.dbus.ReserveDevice1.Priority"]);

    properties["api.dbus.ReserveDevice1"] = rd_name

    -- unlike pipewire-media-session, this logic here keeps the device
    -- acquired at all times and destroys it if someone else acquires
    rd:connect("notify::state", function (rd, pspec)
      local state = rd["state"]

      if device_properties_table[id] ~= properties then
        -- the device was removed while acquiring its reservation
        if state == "acquired" then
          rd:call("release")
        end
        return
      end

      if state == "acquired" then
        -- create the device
        createDevice(parent, id, factory, properties)

      elseif state == "available" then
        -- attempt to acquire again
        rd:call("acquire")

      elseif state == "busy" then
        -- destroy the device
        removeDevice(parent, id)
        parent:store_managed_object(id, nil)
      end
    end)

    rd:connect("release-requested", function (rd)
        if device_properties_table[id] ~= properties then
          return
        end
        log:info("release requested")
        removeDevice(parent, id)
        parent:store_managed_object(id, nil)
        rd:call("release")
    end)

    rd:call("acquire")
  else
    -- create the device
    createDevice(parent, id, factory, properties)
  end
end

function createMonitor ()
  local m = SpaDevice("api.alsa.enum.udev", config.properties)
  if m == nil then
    log:notice("PipeWire's ALSA SPA plugin is missing or broken. " ..
        "Sound cards will not be supported")
    return nil
  end

  -- handle create-object to prepare device
  m:connect("create-object", prepareDevice)

  -- handle object-removed to destroy device reservations and recycle device name
  m:connect("object-removed", function (parent, id)
    removeDevice(parent, id)

    local properties = device_properties_table[id]
    device_properties_table[id] = nil
    if not properties then
      return
    end

    if rd_plugin then
      local rd_name = properties["api.dbus.ReserveDevice1"]
      if rd_name then
        rd_plugin:call("destroy-reservation", rd_name)
      end
    end
    local device_name = properties["device.name"]
    device_names_table[device_name] = nil
    gpu_descs_table[device_name] = nil
    device_recovery_table[device_name] = nil
  end)

  -- reset the name tables to make sure names are recycled
  device_names_table = {}
  gpu_descs_table = {}
  node_names_table = {}
  id_name_table = {}
  device_properties_table = {}
  pending_nodes_table = {}
  device_recovery_table = {}

  -- activate monitor
  log:info("Activating ALSA monitor")
  m:activate(Feature.SpaDevice.ENABLED)
  return m
end

-- if the reserve-device plugin is enabled, at the point of script execution
-- it is expected to be connected. if it is not, assume the d-bus connection
-- has failed and continue without it
if config.reserve_device then
  rd_plugin = Plugin.find("reserve-device")
end
if rd_plugin and rd_plugin:call("get-dbus")["state"] ~= "connected" then
  log:notice("reserve-device plugin is not connected to D-Bus, "
              .. "disabling device reservation")
  rd_plugin = nil
end

-- handle rd_plugin state changes to destroy and re-create the ALSA monitor in
-- case D-Bus service is restarted
if rd_plugin then
  local dbus = rd_plugin:call("get-dbus")
  dbus:connect("notify::state", function (b, pspec)
    local state = b["state"]
    log:info ("rd-plugin state changed to " .. state)
    if state == "connected" then
      log:info ("Creating ALSA monitor")
      monitor = createMonitor()
    elseif state == "closed" then
      log:info ("Destroying ALSA monitor")
      monitor = nil
    end
  end)
end

-- create the monitor
monitor = createMonitor()

devices_om:activate()
split_nodes_om:activate()
