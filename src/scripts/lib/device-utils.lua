-- WirePlumber
--
-- Copyright © 2022 Collabora Ltd.
--
-- SPDX-License-Identifier: MIT

local cutils = require ("common-utils")

local module = {
  -- table of device info
  dev_infos = {},
}

SimpleEventHook {
  name = "lib/device-utils/cleanup-device-info",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "device-removed" },
    },
  },
  execute = function (event)
    local props = event:get_properties ()
    local device_id = props ["object.serial"]
    Log.trace ("cleaning up dev_info for object.serial = " .. device_id)
    module.dev_infos [device_id] = nil
  end
}:register()

function module.get_device_info (self, device)
  local device_properties = device.properties
  local device_id = device_properties ["object.serial"]
  local dev_info = self.dev_infos [device_id]

  -- new device
  if not dev_info then
    local device_name = device_properties ["device.name"]
    if not device_name then
      Log.warning (device, "invalid device.name")
      return nil
    end

    Log.trace (device, string.format (
        "create dev_info for '%s', object.serial = %s", device_name, device_id))

    dev_info = {
      name = device_name,
      active_profile = -1,
      route_infos = {},
    }
    self.dev_infos [device_id] = dev_info
  end

  local set_path = device_properties ["api.bluez5.set"]
  dev_info.asha_set = set_path and set_path:match ("^/asha/(%d+)$")

  return dev_info
end

function module.find_route_info (dev_info, route, return_new)
  local ri = dev_info.route_infos [route.index]
  if return_new then
    if not ri then
      ri = {
        index = route.index,
        name = route.name,
        direction = route.direction,
        devices = route.devices or {},
        profiles = route.profiles,
        priority = route.priority or 0,
        available = route.available or "unknown",
        prev_available = route.available or "unknown",
        active = false,
        prev_active = false,
        save = false,
      }
    end
    -- the ELD info of an existing route can change
    ri.eld = module.get_route_eld (route)
  end
  return ri
end

-- Devices with "bluetooth.disable-autoswitch" set opt out of the global
-- autoswitch setting
function module.is_bluetooth_autoswitch_enabled (device)
  return Settings.get_boolean ("bluetooth.autoswitch-to-headset-profile") and
      not cutils.parseBool (device.properties ["bluetooth.disable-autoswitch"])
end

-- Returns the active profile of the device, or nil
function module.get_active_profile (device)
  for p in device:iterate_params ("Profile") do
    local profile = cutils.parseParam (p, "Profile")
    if profile then
      return profile
    end
  end
  return nil
end

-- Whether the device profile has a route in the given direction
-- ("Input" or "Output")
function module.profile_has_route (device, profile_index, direction)
  for p in device:iterate_params ("EnumRoute") do
    local route = cutils.parseParam (p, "EnumRoute")
    if route and route.direction == direction and route.profiles then
      for _, v in pairs (route.profiles) do
        if v == profile_index then
          return true
        end
      end
    end
  end
  return false
end

-- Returns for example "eld:MONITOR|0x100:surround51"
function module.get_route_eld (route)
  -- route.info is {number_of_items, key1, value1, key2, value2...}
  local items = route.info or {}
  local info = {}
  for i = 2, #items - 1, 2 do
    info [items [i]] = items [i + 1]
  end
  local product = info ["device.product.name"]
  if not product or product == "" then
    return nil
  end
  local port = info ["hdmi.port-id"]
  if port ~= nil and port ~= "" then
    port = "|" .. port
  else
    port = ""
  end
  local variant = route.name:match (":.+") or ""
  return "eld:" .. product .. port .. variant
end

-- strips port info from ELD info like this: "eld:MONITOR|0x100" -> "eld:MONITOR"
function module.eld_product (eld)
  return eld and (eld:gsub ("|[^:]*", "", 1))
end

return module
