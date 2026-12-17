.. _config_migration_0_5:

Migrating configuration from 0.5
================================

The configuration file format is the same in version 0.6, but many settings,
features and configuration sections have been renamed. This is because
WirePlumber now manages *streams* (the port groups of a node) instead of whole
nodes, and the names that referred to nodes now refer to streams. No automatic
migration of old names is performed: settings, features and sections with an
old name are not recognized anymore, so you will have to manually update
your configuration fragments. This document lists the changes and how to
update your configuration.

Settings
--------

The ``node.*`` settings have been renamed to ``stream.*``:

.. list-table::
   :header-rows: 1

   * - 0.5
     - 0.6
   * - ``node.features.audio.no-dsp``
     - ``stream.features.audio.no-dsp``
   * - ``node.features.audio.monitor-ports``
     - ``stream.features.audio.monitor-ports``
   * - ``node.features.audio.control-port``
     - ``stream.features.audio.control-port``
   * - ``node.features.audio.mono``
     - ``stream.features.audio.mono``
   * - ``node.stream.restore-props``
     - ``stream.restore-props``
   * - ``node.stream.restore-target``
     - ``stream.restore-target``
   * - ``node.stream.default-playback-volume``
     - ``stream.default-playback-volume``
   * - ``node.stream.default-capture-volume``
     - ``stream.default-capture-volume``
   * - ``node.stream.default-media-role``
     - ``stream.default-media-role``
   * - ``node.restore-default-targets``
     - ``stream.restore-default-targets``

For example:

* Old format:

  .. code-block::
     :caption: ~/.config/wireplumber/wireplumber.conf.d/80-stream.conf

      wireplumber.settings = {
        node.stream.restore-props = false
        node.stream.default-playback-volume = 0.5
      }

* New format:

  .. code-block::
     :caption: ~/.config/wireplumber/wireplumber.conf.d/80-stream.conf

      wireplumber.settings = {
        stream.restore-props = false
        stream.default-playback-volume = 0.5
      }

See also :ref:`config_settings`.

Configuration sections
----------------------

The following sections have been renamed:

.. list-table::
   :header-rows: 1

   * - 0.5
     - 0.6
   * - ``node.filter-graph.rules``
     - ``stream.filter-graph.rules``
   * - ``node.software-dsp.rules``
     - ``stream.software-dsp.rules``
   * - ``node.software-dsp.graph``
     - ``stream.software-dsp.graph``

The content of these sections has not changed, so renaming the section is
enough. For example:

* Old format:

  .. code-block::
     :caption: ~/.config/wireplumber/wireplumber.conf.d/80-dsp.conf

      node.software-dsp.rules = [
        {
          matches = [
            { node.name = "alsa_output.platform-sound.HiFi__Speaker__sink" }
          ]
          actions = {
            create-filter = {
              filter-path = "/usr/share/wireplumber/dsp/speaker.conf"
              hide-parent = true
            }
          }
        }
      ]

* New format:

  .. code-block::
     :caption: ~/.config/wireplumber/wireplumber.conf.d/80-dsp.conf

      stream.software-dsp.rules = [
        {
          matches = [
            { node.name = "alsa_output.platform-sound.HiFi__Speaker__sink" }
          ]
          actions = {
            create-filter = {
              filter-path = "/usr/share/wireplumber/dsp/speaker.conf"
              hide-parent = true
            }
          }
        }
      ]

Files loaded with ``filter-path`` must also rename their top-level
``node.software-dsp.graph`` section to ``stream.software-dsp.graph``.

The ``stream.rules``, ``stream.software-dsp.rules`` and
``stream.filter-graph.rules`` sections are now evaluated against each stream of
a node. The properties of the node can still be matched as before, and the
properties of the stream, such as ``@gobject.port-group``, can be matched in
addition. See :ref:`config_rules`.

Features
--------

Many features have been renamed. This matters if your configuration enables or
disables them in ``wireplumber.profiles``, or if your custom components list
them in ``requires``, ``wants`` or ``after``. A component that requires an old
feature name fails to load with a "no component provides ..." error.

.. list-table::
   :header-rows: 1

   * - 0.5
     - 0.6
   * - ``node.software-dsp``
     - ``stream.software-dsp``
   * - ``node.audio-group``
     - ``stream.audio-group``
   * - ``hooks.filter.graph``
     - ``hooks.stream.filter.graph``
   * - ``hooks.stream.state``
     - ``hooks.stream.state-props`` and ``hooks.stream.state-target``
   * - ``policy.default-nodes``
     - ``policy.default-streams``
   * - ``hooks.default-nodes.rescan``
     - ``hooks.default-streams.rescan``
   * - ``hooks.default-nodes.find-selected``
     - ``hooks.default-streams.find-configured``
   * - ``hooks.default-nodes.find-best``
     - ``hooks.default-streams.find-best``
   * - ``hooks.default-nodes.state``
     - ``hooks.default-streams.state``
   * - ``hooks.default-nodes.apply``
     - ``hooks.default-streams.apply``
   * - ``api.default-nodes``
     - ``support.default-streams``
   * - ``api.mixer``
     - ``support.audio-mixer``
   * - ``api.file-monitor``
     - ``support.file-monitor``
   * - ``api.notifications``
     - ``support.notifications``
   * - ``hooks.linking.rescan-on-linkable``
     - ``hooks.linking.rescan-on-stream``
   * - ``hooks.linking.target.prepare-link``
     - ``hooks.linking.stream-link.prepare``
   * - ``hooks.linking.target.link``
     - ``hooks.linking.stream-link.create``
   * - ``hooks.linking.pause-playback``
     - ``hooks.linking.pause-mpris``
   * - ``hooks.linking.role-based.rescan``
     - ``hooks.linking.stream-link.handle-media-role``
   * - ``hooks.node.role-based.default-volume``
     - ``hooks.stream.role-based.default-volume``

The following features have been removed:

* ``hooks.node.create-session-item``, ``si.node``, ``si.audio-adapter`` and
  ``si.standard-link``: session items have been replaced by streams and stream
  links, which are managed by the new ``support.stream-manager`` and
  ``support.stream-link-manager`` features.
* ``support.export-core``: use ``support.client-context`` instead.

The stream hooks have also been moved out of ``policy.node`` into the new
``policy.stream`` feature, which is required by ``policy.standard``.

For example, to enable software DSP and disable the restoring of stream
properties and targets:

* Old format:

  .. code-block::
     :caption: ~/.config/wireplumber/wireplumber.conf.d/80-features.conf

      wireplumber.profiles = {
        main = {
          node.software-dsp = required
          hooks.stream.state = disabled
        }
      }

* New format:

  .. code-block::
     :caption: ~/.config/wireplumber/wireplumber.conf.d/80-features.conf

      wireplumber.profiles = {
        main = {
          stream.software-dsp = required
          hooks.stream.state-props = disabled
          hooks.stream.state-target = disabled
        }
      }

If you use the ``mixin.stateless`` profile, it has been updated to disable the
new features, so nothing has to be done there.

See also :ref:`config_features` and :ref:`config_components_and_profiles`.

State files
-----------

The state files are now kept in a sub-directory named after the API version,
such as ``~/.local/state/wireplumber/0.6``, and the state of the default nodes
is now stored in a file called ``default-streams`` instead of
``default-nodes``. The state saved by 0.5 is not loaded, so the default
devices, device profiles and routes, and the volumes and targets of streams
are chosen again on the first start, and are saved again from then on.

See also :ref:`state_locations`.

Custom Lua scripts
------------------

Custom scripts that used the ``default-nodes-api`` or ``mixer-api`` plugins
must use the :ref:`DefaultStreams <lua_default_stream_api>` and
:ref:`AudioMixer <lua_audio_mixer_api>` APIs instead, and require the
``support.default-streams`` and ``support.audio-mixer`` features. The
``file-monitor-api`` and ``notifications-api`` plugins are now called
``file-monitor`` and ``notifications``. ``Core.require_api()`` has been
replaced by :func:`Core.load_component`, which takes the name and the type of
a component, such as ``libwireplumber-module-file-monitor`` and ``module``.
Its callback takes an error instead of the plugins, which have to be looked
up with :func:`Plugin.find`. Errors, such as those passed to the callbacks of
:func:`Object.activate` and :func:`Core.sync` or returned when applying rules,
are now GError objects instead of message strings. They still convert to their
message with ``tostring()`` and ``..``, but string methods such as
``err:match()`` need ``tostring (err)`` first. **wpexec** no longer loads the
standard event source, so scripts that use event hooks have to load
``libwireplumber-module-standard-event-source`` with
:func:`Core.load_component`. Scripts that worked with session items must be
ported to :ref:`Streams <lua_streams_api>` and
:ref:`Stream Links <lua_stream_links_api>`.
