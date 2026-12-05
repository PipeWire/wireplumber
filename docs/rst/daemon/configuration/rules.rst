.. _config_rules:

Configuration rules
===================

Some of the static option sections in the configuration file are used to define
rules that are evaluated by WirePlumber at runtime. These rules are typically
used to match objects and perform actions on them. For example, the
``monitor.alsa.rules`` section is used to define rules that are evaluated by
the ALSA monitor to match ALSA devices and update their properties.

This page describes the syntax of these rules, the special keys that they can
use and what each key matches, and lists the sections that hold rules.

.. _config_rules_syntax:

Rule syntax
-----------

The syntax of these rules is based on the syntax of
`PipeWire's rules <https://gitlab.freedesktop.org/pipewire/pipewire/-/wikis/Config-PipeWire#rules>`_,
with the extensions described below.

A rule is always a JSON object with two keys: ``matches`` and ``actions``. The
``matches`` key is used to define the conditions that need to be met for the
rule to be evaluated as true, and the ``actions`` key is used to define the
actions that are performed when the rule is evaluated as true.

The ``matches`` key is always a JSON array of objects, where each object
defines a condition that needs to be met. Each condition is a list of key-value
pairs, where the key is the name of the property that is being matched, and the
value is the value that the property needs to have. Within a condition, all
the key-value pairs are combined with a logical AND, and all the conditions in
the ``matches`` array are combined with a logical OR.

The ``actions`` key is always a JSON object, where each key-value pair defines
an action that is performed when the rule is evaluated as true. The action
name is specific to the rule and is defined by the rule's documentation, but
most frequently you will see the ``update-props`` action, which is used to
update the properties of the matched object.

For example:

.. code-block::

   some.theoretical.rules = [
     {
       matches = [
         {
           object.name = "my_object"
           object.profile.name = "my_profile"
         }
         {
           object.name = "other_object"
         }
       ]
       actions = {
         update-props = {
           object.tag = "matched_by_my_rule"
         }
       }
     }
   ]

This rule is equivalent to the following expression:

.. code-block:: python

   if (properties["object.name"] == "my_object" and properties["object.profile.name"] == "my_profile") or (properties["object.name"] == "other_object"):
        properties["object.tag"] = "matched_by_my_rule"

Property values
^^^^^^^^^^^^^^^

In the ``matches`` array, it is also possible to use regular expressions to match
property values. For example, to match all nodes with a name that starts with
``my_``, you can use the following condition:

.. code-block::

   matches = [
     {
       node.name = "~my_.*"
     }
   ]

The ``~`` character signifies that the value is a regular expression. The exact
syntax of the regular expressions is the POSIX extended regex syntax, as
described in the `regex (7)` man page.

In addition to regular expressions, you may also use the ``!`` character to
negate a condition. For example, to match all nodes with a name that does not
start with ``my_``, you can use the following condition:

.. code-block::

   matches = [
     {
       node.name = "!~my_.*"
     }
   ]

The ``!`` character can be used with or without a regular expression. For
example, to match all nodes with a name that is not equal to ``my_node``,
you can use the following condition:

.. code-block::

   matches = [
     {
       node.name = "!my_node"
     }
   ]

The value ``null`` can be used to match properties that are not set. For
example, to match all nodes that have no ``media.role`` property, you can use
the following condition:

.. code-block::

   matches = [
     {
       media.role = null
     }
   ]

Similarly, ``!null`` matches properties that are set, with any value. For
example, to match all nodes that have a ``media.role`` property, you can use
the following condition:

.. code-block::

   matches = [
     {
       media.role = !null
     }
   ]

Property keys
^^^^^^^^^^^^^

A key is usually the name of the property to match, as is. Keys that start
with ``@`` are special instead: they tell WirePlumber what to match, or where
to look for the property.

Some rules are evaluated against ``WpProperties`` only (for example, the
properties of a node that a monitor is about to create). Others are evaluated
against an existing ``WpGlobalProxy``, such as a ``WpClient`` or a
``WpDevice``, or a ``WpStream``. What each key matches depends on it. See the
table below:

.. list-table::
   :widths: 19 27 27 27
   :header-rows: 1

   * - Key
     - Evaluated against ``WpProperties``
     - Evaluated against ``WpGlobalProxy``
     - Evaluated against ``WpStream``
   * - ``@type``
     - Only ``properties`` matches
     - Any global subclass can match: ``client``, ``device``, ``node``,
       ``port``, etc.
     - Only ``stream`` matches
   * - ``@wp.`` (same as no prefix)
     - The properties themselves
     - All the available properties: the PipeWire properties, which also
       hold the global ones, the extra properties of the section and the ones
       set by previous rules
     - All the available properties: the PipeWire and global properties of
       the node, the ones of the stream, the extra properties of the section
       and the ones set by previous rules
   * - ``@pw.``
     - Never matches
     - The PipeWire properties of the global
     - The PipeWire properties of the node of the stream
   * - ``@pw-global.``
     - Never matches
     - The global properties of the global
     - The global properties of the node of the stream
   * - ``@gobject.``
     - Never matches
     - The GObject properties of the global, e.g. ``bound-id``
     - The GObject properties of the stream, e.g. ``port-group``
   * - ``@associated.<key>``
     - The global whose id is in ``<key>`` of the properties
     - The global whose id is in ``<key>`` of the global properties
     - The global whose id is in ``<key>`` of the global properties of the
       node of the stream
   * - ``@referenced.<key>``
     - The globals whose ``<key>`` is the ``object.id`` of the properties, so
       it never matches without ``object.id``
     - The globals whose ``<key>`` is the id of the global
     - The globals whose ``<key>`` is the id of the node of the stream

.. note::

   ``@type`` is optional. Its value is the type without the ``Wp`` prefix,
   e.g. ``node`` or ``stream``. It is only useful in sections that are
   evaluated against objects of different types. If it is set to the wrong
   type, the match object never matches.

The value of an ``@associated.`` or ``@referenced.`` key is not a property
value, but another match object, which the other global must match. For
example, this matches the streams of Flatpak clients, as the client of a
stream is the global whose id is in its ``client.id`` property:

.. code-block::

   matches = [
     {
       @type = stream
       @associated.client.id = {
         @type = client
         pipewire.sec.flatpak = true
       }
     }
   ]

And this matches the nodes that have at least one outgoing link, as a link
has the id of its output node in its ``link.output.node`` property:

.. code-block::

   matches = [
     {
       @type = node
       @referenced.link.output.node = {
         @type = link
       }
     }
   ]

.. important::

   Inside ``@associated.`` and ``@referenced.``, keys only match the global
   properties of the other global. ``@pw.`` and ``@gobject.`` keys are not
   allowed there. This is because the registry only knows about global
   properties.

Sections
--------

.. list-table::
   :widths: 28 37 25 10
   :header-rows: 1

   * - Section
     - Description
     - Evaluated against
     - Conditions
   * - :ref:`wireplumber.components.rules <config_components_and_profiles>`
     - Modifies the entries of ``wireplumber.components``
     - ``WpProperties``
     - No
   * - :ref:`monitor.alsa.rules <config_alsa>`
     - Sets properties on ALSA devices and nodes
     - ``WpProperties``
     - No
   * - :ref:`monitor.bluez.rules <config_bluetooth>`
     - Sets properties on Bluetooth devices and nodes
     - ``WpProperties``
     - No
   * - :ref:`monitor.bluez-midi.rules <config_bluetooth>`
     - Sets properties on Bluetooth MIDI nodes
     - ``WpProperties``
     - No
   * - :ref:`monitor.libcamera.rules <config_video>`
     - Sets properties on libcamera devices and nodes
     - ``WpProperties``
     - No
   * - :ref:`monitor.v4l2.rules <config_video>`
     - Sets properties on V4L2 devices and nodes
     - ``WpProperties``
     - No
   * - :ref:`access.rules <config_access_rules>`
     - Decides the permissions of clients
     - ``WpClient``
     - No
   * - :ref:`access.permission-managers <config_access_permission_managers>`
     - Sets per-object permissions for clients
     - ``WpGlobalProxy`` or ``WpStream``
     - No
   * - :ref:`device.profile.priority.rules <config_profile_priority_rules>`
     - Sets the preferred profiles of devices
     - ``WpDevice``
     - No
   * - :ref:`stream.rules <config_stream>`
     - Controls how the state of streams is restored
     - ``WpStream``
     - No
   * - :ref:`stream.software-dsp.rules <config_software_dsp_filter_node>`
     - Creates filter nodes for streams
     - ``WpStream``
     - No
   * - :ref:`stream.filter-graph.rules <config_filter_graph>`
     - Attaches filter graphs to streams, when conditions are satisfied
     - ``WpStream``
     - Yes

Examples
--------

Disable the HDMI outputs of all ALSA cards. ``@type = properties`` is
optional here, since these rules are evaluated against properties only:

.. code-block::

   monitor.alsa.rules = [
     {
       matches = [
         {
           @type = properties
           node.name = "~alsa_output.*hdmi.*"
         }
       ]
       actions = {
         update-props = {
           node.disabled = true
         }
       }
     }
   ]

Don't restore the target of the ``playback`` streams of Flatpak clients.
``@gobject.port-group`` matches the port group of the stream, and
``@associated.client.id`` matches its client:

.. code-block::

   stream.rules = [
     {
       matches = [
         {
           @type = stream
           @gobject.port-group = "playback"
           @associated.client.id = {
             @type = client
             pipewire.sec.flatpak = true
           }
         }
       ]
       actions = {
         update-props = {
           state.restore-target = false
         }
       }
     }
   ]

Give all permissions to the Flatpak clients that are managers.
``@pw-global.`` reads ``pipewire.sec.flatpak`` from the global properties of
the client. ``pipewire.sec.flatpak`` or ``@wp.pipewire.sec.flatpak`` would also
work, as they match all the available properties:

.. code-block::

   access.rules = [
     {
       matches = [
         {
           @type = client
           @pw-global.pipewire.sec.flatpak = true
           media.category = "Manager"
         }
       ]
       actions = {
         update-props = {
           default_permissions = "all"
         }
       }
     }
   ]

A permission manager that hides everything except the audio sinks, which its
clients can see, and the ``Music`` streams, which they can also use. The
``access.rules`` give it to the ``my-music-player`` client:

.. code-block::

   access.permission-managers = [
     {
       name = "music-only"
       default_permissions = "-"
       core_permissions = "rx"
       rules = [
         {
           matches = [
             {
               @type = node
               media.class = "Audio/Sink"
             }
           ]
           actions = {
             set-permissions = "r"
           }
         }
         {
           matches = [
             {
               @type = stream
               media.role = "Music"
             }
           ]
           actions = {
             set-permissions = "rx"
           }
         }
       ]
     }
   ]

   access.rules = [
     {
       matches = [
         {
           application.name = "my-music-player"
         }
       ]
       actions = {
         update-props = {
           permission_manager_name = "music-only"
         }
       }
     }
   ]

Add a noise suppression filter to all audio source streams, but only while
the ``my-call-app`` client is connected:

.. code-block::

   stream.filter-graph.rules = [
     {
       matches = [
         {
           @type = stream
           media.class = "Audio/Source"
         }
       ]
       conditions = [
         {
           matches = [
             {
               @type = client
               application.name = "my-call-app"
             }
           ]
         }
       ]
       actions = {
         create-filter-graph = [
           {
             nodes = [
               {
                 type = ladspa
                 name = rnnoise
                 plugin = librnnoise_ladspa
                 label = noise_suppressor_stereo
               }
             ]
           }
         ]
       }
     }
   ]
