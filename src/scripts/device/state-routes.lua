-- WirePlumber
--
-- Copyright © 2021-2022 Collabora Ltd.
--    @author George Kiagiadakis <george.kiagiadakis@collabora.com>
--
-- Based on default-routes.c from pipewire-media-session
-- Copyright © 2020 Wim Taymans
--
-- SPDX-License-Identifier: MIT
--
-- This file contains all the logic related to saving device routes and their
-- properties to a state file and restoring both the routes selection and
-- the properties of routes later on.
--

cutils = require ("common-utils")
dutils = require ("device-utils")
log = Log.open_topic ("s-device")

-- finish activation once the state is loaded
Script.async_activation = true

-- the state meta storage
state_meta = StateMetadata ("default-routes")

-- hook to restore routes selection for a newly selected profile
-- or for routes that became available again
find_stored_routes_hook = SimpleEventHook {
  name = "device/find-stored-routes",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "select-routes" },
      Constraint { "profile.active-device-ids", "is-present" },
    },
  },
  execute = function (event)
    local device = event:get_subject ()
    local event_properties = event:get_properties ()
    local profile_name = event_properties ["profile.name"]
    local profile_changed = cutils.parseBool (event_properties ["profile.changed"])
    local active_ids = event_properties ["profile.active-device-ids"]
    local selected_routes = event:get_data ("selected-routes") or Properties()

    local dev_info = dutils:get_device_info (device)
    assert (dev_info)

    -- get the stored routes for this profile
    -- skip the hook if there are no stored routes, there is no point
    local spr = getStoredProfileRoutes (dev_info, profile_name)
    if #spr == 0 then
      return
    end

    local spr_products = {}
    for _, name in ipairs (spr) do
      table.insert (spr_products, dutils.eld_product (name))
    end

    -- active IDs are exchanged in JSON format
    active_ids = Json.Raw (active_ids):parse ()

    for _, device_id in ipairs (active_ids) do
      -- if a previous hook already selected a route for this device_id, skip it
      if selected_routes [tostring (device_id)] then
        goto next_device_id
      end

      log:info (device, "restoring route for device ID " .. tostring (device_id));

      local route_info = nil

      -- find a route that was previously stored for a device_id
      local best = 0
      for _, ri in pairs (dev_info.route_infos) do
        if cutils.arrayContains (ri.devices, tonumber (device_id)) and
            (ri.profiles == nil or cutils.arrayContains (ri.profiles, dev_info.active_profile)) and
            (profile_changed or ri.appeared or ri.available ~= ri.prev_available) then
          local score = (cutils.arrayContains (spr, ri.eld) and 4 or 0) +
              (cutils.arrayContains (spr_products, dutils.eld_product (ri.eld)) and 2 or 0) +
              (cutils.arrayContains (spr, ri.name) and 1 or 0)
          if score > best then
            route_info = ri
            best = score
          end
        end
      end

      if route_info then
        -- we found a stored route
        if route_info.available == "no" then
          log:info (device, "stored route '" .. route_info.name .. "' not available")
          -- not available, try to find next best
          route_info = nil
        else
          log:info (device, "found stored route: " .. route_info.name)
        end
      end

      if route_info then
        selected_routes [tostring (device_id)] =
            Json.Object { index = route_info.index }:to_string ()
      end

      ::next_device_id::
    end

    -- save the selected routes for the apply-routes hook
    event:set_data ("selected-routes", selected_routes)
  end
}

-- extract the "selected-routes" event data and augment it to include
-- the route properties, as they were stored in the state file;
-- this is the last step before applying the routes
apply_route_props_hook = SimpleEventHook {
  name = "device/apply-route-props",
  after = { "device/find-stored-routes", "device/find-best-routes" },
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "select-routes" },
    },
  },
  execute = function (event)
    local device = event:get_subject ()
    local selected_routes = event:get_data ("selected-routes") or Properties()
    local new_selected_routes = {}

    local dev_info = dutils:get_device_info (device)
    assert (dev_info)

    if selected_routes:get_count () == 0 then
      log:info (device, "No routes selected to set on " .. dev_info.name)
      return
    end

    for device_id, route in pairs (selected_routes) do
       -- JSON to lua table
      route = Json.Raw (route):parse ()

      local route_info = dutils.find_route_info (dev_info, route, false)
      migrateAshaRouteProps (dev_info, route_info)
      local props = getStoredRouteProps (dev_info, route_info)

      -- convert arrays to Json
      if props.channelVolumes then
        props.channelVolumes = Json.Array (props.channelVolumes)
      end
      if props.channelMap then
        props.channelMap = Json.Array (props.channelMap)
      end
      if props.iec958Codecs then
        props.iec958Codecs = Json.Array (props.iec958Codecs)
      end

      local json = Json.Object {
        index = route_info.index,
        props = Json.Object (props),
      }
      new_selected_routes [device_id] = json:to_string ()
    end

    -- save the selected routes for the apply-routes hook
    event:set_data ("selected-routes", new_selected_routes)
  end
}

store_or_restore_routes_hook = AsyncEventHook {
  name = "device/store-or-restore-routes",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "device-params-changed" },
      Constraint { "event.subject.param-id", "=", "Route" },
    },
  },
  steps = {
    start = {
      next = "none",
      execute = function (event, transition)
        local source = event:get_source ()
        local device = event:get_subject ()

        -- Make sure the routes are always updated before evaluating them.
        -- https://gitlab.freedesktop.org/pipewire/wireplumber/-/issues/762
        device:enum_params ("EnumRoute", function (enum_route_it, e)
          local selected_routes = {}
          local push_select_routes = false

          -- check for error
          if e then
            transition:return_error ("failed to enum routes: "
                .. tostring (e));
            return
          end

          -- Make sure the device is still valid
          if (device:get_active_features() & Feature.Proxy.BOUND) == 0 then
            transition:advance ()
            return
          end

          local dev_info = dutils:get_device_info (device)
          if not dev_info then
            transition:advance ()
            return
          end

          local new_route_infos = {}

          -- look at all the routes and update/reset cached information
          for p in enum_route_it:iterate() do
            -- parse pod
            local route = cutils.parseParam (p, "EnumRoute")
            if not route then
              goto skip_enum_route
            end

            -- find cached route information
            local route_info = dutils.find_route_info (dev_info, route, true)
            if not route_info then
              goto skip_enum_route
            end

            -- update properties
            route_info.prev_active = route_info.active
            route_info.active = false
            route_info.save = false

            -- store
            new_route_infos [route.index] = route_info

            ::skip_enum_route::
          end

          -- update route_infos with new prev_active, active and save changes
          dev_info.route_infos = new_route_infos
          new_route_infos = nil

          -- check for changes in the active routes
          for p in device:iterate_params ("Route") do
            local route = cutils.parseParam (p, "Route")
            if not route then
              goto skip_route
            end

            -- get cached route info and at the same time
            -- ensure that the route is also in EnumRoute
            local route_info = dutils.find_route_info (dev_info, route, false)
            if not route_info then
              goto skip_route
            end

            -- update route_info state
            route_info.active = true
            route_info.save = route.save

            if not route_info.prev_active then
              -- a new route is now active, restore the volume and
              -- make sure we save this as a preferred route
              log:info (device,
                  string.format ("new active route(%s) found of device(%s)",
                      route.name, dev_info.name))
              route_info.prev_active = true
              route_info.active = true

              selected_routes [tostring (route.device)] =
                  Json.Object { index = route_info.index }:to_string ()
              push_select_routes = true

            elseif route.available ~= "no" and route.save and route.props then
              -- just save route properties
              log:info (device,
                  string.format ("storing route(%s) props of device(%s)",
                    route.name, dev_info.name))

              saveRouteProps (dev_info, route, route_info.eld)
            end

            ::skip_route::
          end

          -- save selected routes for the active profile
          for p in device:iterate_params ("Profile") do
            local profile = cutils.parseParam (p, "Profile")
            saveProfileRoutes (dev_info, profile.name)
          end

          -- push a select-routes event to re-apply the routes with new properties
          if push_select_routes then
            local e = source:call ("create-event", "select-routes", device, nil)
            e:set_data ("selected-routes", selected_routes)
            EventDispatcher.push_event (e)
          end

          transition:advance ()
        end)
      end
    }
  }
}

local function routePropsKey (dev_info, route, name)
  name = name or route.name
  if dev_info.asha_set and route.direction == "Output" then
    return "bluez_set.asha_" .. dev_info.asha_set .. ":output:" .. name
  end
  return dev_info.name .. ":" .. route.direction:lower () .. ":" .. name
end

function saveRouteProps (dev_info, route, eld)
  local props = route.props.properties
  local key = routePropsKey (dev_info, route)
  local value = Json.Object {
    eld = eld,
    volume = props.volume,
    mute = props.mute,
    channelVolumes = props.channelVolumes and Json.Array (props.channelVolumes),
    channelMap = props.channelMap and Json.Array (props.channelMap),
    latencyOffsetNsec = props.latencyOffsetNsec,
    iec958Codecs = props.iec958Codecs and Json.Array (props.iec958Codecs),
  }:to_string ()

  state_meta:set (key, value)
  if eld then
    state_meta:set (routePropsKey (dev_info, route, eld), value)
    state_meta:set (routePropsKey (dev_info, route, dutils.eld_product (eld)), value)
  end
end

-- copies existing per-device route preferences to the ASHA set on first use
function migrateAshaRouteProps (dev_info, route)
  local key = routePropsKey (dev_info, route)
  if state_meta:get (key) or not dev_info.asha_set or
      route.direction ~= "Output" then
    return
  end

  local prefix = dev_info.name .. ":output:"
  local value = state_meta:get (prefix .. route.name) or
      state_meta:get ((prefix .. route.name:gsub ("%-set%-", "-")))
  if value then
    state_meta:set (key, value)
  end
end

function getStoredRouteProps (dev_info, route)
  local function get (name)
    local value = state_meta:get (routePropsKey (dev_info, route, name))
    local json = value and Json.Raw (value)
    if json and json:is_object () then
      return json:parse ()
    end
  end

  -- the props stored by name are of the same display, unless it was moved
  local props = get (route.name)
  if route.eld and (props == nil or props.eld ~= route.eld) then
    props = get (route.eld) or get (dutils.eld_product (route.eld)) or props
  end
  props = props or {}
  props.eld = nil
  return props
end

-- stores an array with the route names that are selected
-- for the given device and profile
function saveProfileRoutes (dev_info, profile_name)
  -- select only routes with save == true
  local routes = {}
  for idx, ri in pairs (dev_info.route_infos) do
    if ri.save then
      table.insert (routes, ri.name)
      if ri.eld then
        table.insert (routes, ri.eld)
      end
    end
  end

  if #routes > 0 then
    local key = dev_info.name .. ":profile:" .. profile_name
    state_meta:set (key, Json.Array (routes):to_string())
  end
end

-- returns an array of the route names that were previously selected
-- for the given device and profile
function getStoredProfileRoutes (dev_info, profile_name)
  local key = dev_info.name .. ":profile:" .. profile_name
  local value = state_meta:get (key)
  if value then
    local json = Json.Raw (value)
    if json and json:is_array () then
      return json:parse ()
    end
  end
  return {}
end

function toggleState (enable)
  if enable then
    find_stored_routes_hook:register ()
    apply_route_props_hook:register ()
    store_or_restore_routes_hook:register ()
  else
    find_stored_routes_hook:remove ()
    apply_route_props_hook:remove ()
    store_or_restore_routes_hook:remove ()
  end
end

toggle_state_on_setting_changed_hook = SimpleEventHook {
  name = "device/toggle-state-routes-on-setting-changed",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "setting-changed" },
      Constraint { "event.subject.key", "=", "device.restore-routes" },
    },
  },
  execute = function (event)
    toggleState (Settings.get_boolean ("device.restore-routes"))
  end
}

state_meta:activate (Features.ALL, function (_, e)
  if e then
    log:warning ("failed to activate state metadata: " .. e)
  end

  toggle_state_on_setting_changed_hook:register ()
  toggleState (Settings.get_boolean ("device.restore-routes"))

  Script:finish_activation ()
end)
