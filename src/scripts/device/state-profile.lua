-- WirePlumber
--
-- Copyright © 2022 Collabora Ltd.
--
-- SPDX-License-Identifier: MIT
--
-- This file contains all the logic related to saving device profiles
-- to a state file and restoring them later on.

-- A devices profile needs to be selected for any new device. the script selects
-- the device profile from the user preferences, as well as store the user
-- selected device profile to state file

cutils = require ("common-utils")
dutils = require ("device-utils")
log = Log.open_topic ("s-device")

-- finish activation once the state is loaded
Script.async_activation = true

-- the state meta storage
state_meta = StateMetadata ("default-profile")

-- get the profile matching the stored profile by the ELD info
local function movedProfile (device, stored, eld)
  local indexes = {}
  for p in device:iterate_params ("EnumRoute") do
    local route = cutils.parseParam (p, "EnumRoute")
    if route and dutils.eld_product (dutils.get_route_eld (route)) == dutils.eld_product (eld) then
      for _, index in ipairs (route.profiles or {}) do
        table.insert (indexes, index)
      end
    end
  end

  -- "output:hdmi-stereo-extra1" -> "output:hdmi-stereo",
  -- "ac3-encoder:hdmi-output-1" -> "ac3-encoder:hdmi-output"
  local function base (name)
    return (name:gsub ("%-extra%d+", ""):gsub ("%-%d+$", ""))
  end

  -- the stored name wins when identical displays have the same ELD
  local found = nil
  for p in device:iterate_params ("EnumProfile") do
    local profile = cutils.parseParam (p, "EnumProfile")
    if cutils.arrayContains (indexes, profile.index) and
        base (profile.name) == base (stored) then
      if profile.name == stored then
        return profile.name
      end
      found = found or profile.name
    end
  end
  return found
end

find_stored_profile_hook = SimpleEventHook {
  name = "device/find-stored-profile",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "select-profile" },
    },
  },
  execute = function (event)
    local selected_profile = event:get_data ("selected-profile")

    -- skip hook if profile is already selected
    if selected_profile then
      return
    end

    local device = event:get_subject ()
    local device_props = device.properties
    local dev_name = device_props["device.name"]
    local dont_restore_off_profile = cutils.parseBool (
        device_props["session.dont-restore-off-profile"])
    if not dev_name then
      log:warning (device, "invalid device.name")
      return
    end

    local profile_name = state_meta:get (dev_name)
    local eld = state_meta:get (dev_name .. ":eld")
    if profile_name and eld then
      local name = movedProfile (device, profile_name, eld)
      if name and name ~= profile_name then
        log:info (device, string.format ("stored profile '%s' of '%s' is now '%s'",
            profile_name, eld, name))
        profile_name = name
      end
    end

    if profile_name then
      for p in device:iterate_params ("EnumProfile") do
        local profile = cutils.parseParam (p, "EnumProfile")
        if profile.name == profile_name and profile.available ~= "no" and
            (not dont_restore_off_profile or profile.index ~= 0) then
          selected_profile = profile
          break
        end
      end
    end

    if selected_profile then
      log:info (device, string.format (
          "Found stored profile '%s' (%d) for device '%s'",
          selected_profile.name, selected_profile.index, dev_name))
      event:set_data ("selected-profile", selected_profile)
    end
  end
}

store_user_selected_profile_hook = SimpleEventHook {
  name = "device/store-user-selected-profile",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "device-params-changed" },
      Constraint { "event.subject.param-id", "=", "Profile" },
    },
  },
  execute = function (event)
    local device = event:get_subject ()

    for p in device:iterate_params ("Profile") do
      local profile = cutils.parseParam (p, "Profile")
      if profile.save then
        -- store only if this was a user-generated action (save == true)
        updateStoredProfile (device, profile)
      end
    end
  end
}

function updateStoredProfile (device, profile)
  local dev_name = device.properties["device.name"]
  local index = nil

  if not dev_name then
    log:warning (device, "invalid device.name")
    return
  end

  log:debug (device, string.format (
      "update stored profile to '%s' (%d) for device '%s'",
      profile.name, profile.index, dev_name))

  -- check if the new profile is the same as the current one
  if state_meta:get (dev_name) == profile.name then
    log:debug (device, " ... profile is already stored")
    return
  end

  -- find the full profile from EnumProfile, making also sure that the
  -- user / client application has actually set an existing profile
  for p in device:iterate_params ("EnumProfile") do
    local enum_profile = cutils.parseParam (p, "EnumProfile")
    if enum_profile.name == profile.name then
      index = enum_profile.index
    end
  end

  if not index then
    log:info (device, string.format (
        "profile '%s' (%d) is not valid on device '%s'",
        profile.name, profile.index, dev_name))
    return
  end

  state_meta:set (dev_name, profile.name)
  local value = nil
  for p in device:iterate_params ("EnumRoute") do
    local route = cutils.parseParam (p, "EnumRoute")
    local eld = route and dutils.get_route_eld (route)
    if eld and cutils.arrayContains (route.profiles or {}, index) then
      value = eld
      break
    end
  end
  state_meta:set (dev_name .. ":eld", value)

  log:info (device, string.format (
      "stored profile '%s' (%d) for device '%s'",
      profile.name, index, dev_name))
end

reevaluate_on_state_changed_hook = SimpleEventHook {
  name = "device/reevaluate-on-state-changed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "metadata-changed" },
      Constraint { "metadata.name", "=", "default-profile" },
    },
  },
  execute = function (event)
    local props = event:get_properties ()
    local key = props ["event.subject.key"]
    local value = props ["event.subject.value"]
    local source = event:get_source ()
    local device_om = source:call ("get-object-manager", "device")

    for device in device_om:iterate () do
      -- a missing key means that the whole state was cleared
      if key == nil or device.properties ["device.name"] == key then
        -- nothing to do if the device already uses the stored profile; this
        -- also skips the changes made by updateStoredProfile ()
        local current = nil
        for p in device:iterate_params ("Profile") do
          current = cutils.parseParam (p, "Profile").name
        end
        if value == nil or value ~= current then
          source:call ("push-event", "select-profile", device, nil)
        end
      end
    end
  end
}

function toggleState (enable)
  if enable then
    find_stored_profile_hook:register ()
    store_user_selected_profile_hook:register ()
    reevaluate_on_state_changed_hook:register ()
  else
    find_stored_profile_hook:remove ()
    store_user_selected_profile_hook:remove ()
    reevaluate_on_state_changed_hook:remove ()
  end
end

toggle_state_on_setting_changed_hook = SimpleEventHook {
  name = "device/toggle-state-profile-on-setting-changed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "setting-changed" },
      Constraint { "event.subject.key", "=", "device.restore-profile" },
    },
  },
  execute = function (event)
    toggleState (Settings.get_boolean ("device.restore-profile"))
  end
}

state_meta:activate (Features.ALL, function (_, e)
  if e then
    log:warning ("failed to activate state metadata: " .. e)
  end

  toggle_state_on_setting_changed_hook:register ()
  toggleState (Settings.get_boolean ("device.restore-profile"))

  Script:finish_activation ()
end)
