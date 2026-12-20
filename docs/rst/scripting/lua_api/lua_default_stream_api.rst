.. _lua_default_stream_api:

Default Streams
===============

The ``DefaultStreams`` API gives scripts access to the default streams
of each media class ("Audio/Sink", "Audio/Source" and "Video/Source"). The
defaults are read from the ``default`` metadata, where each of them is stored
as the name of a node and the port group of the stream.

This binds the :ref:`WpDefaultStreams <default_streams_api>` C
API. All the functions are static; the underlying ``WpDefaultStreams``
object is looked up automatically. They return nil (or false) if the
``default-streams`` component is not loaded.

.. function:: DefaultStreams.get_stream(media_class)

   Binds :c:func:`wp_default_streams_get_stream`

   Returns the stream of the default node that has the default port group, or
   the first stream of the default node if there is no such stream.

   :param string media_class: "Audio/Sink", "Audio/Source" or "Video/Source"
   :returns: the default stream, or nil if there is none
   :rtype: Stream

.. function:: DefaultStreams.get_configured_stream(media_class)

   Binds :c:func:`wp_default_streams_get_configured_stream`

   :param string media_class: "Audio/Sink", "Audio/Source" or "Video/Source"
   :returns: the node name and the stream name (port group) of the configured
     default stream; the node name is nil if there is no configured default
     stream, and the stream name is nil if it has none
   :rtype: string, string

.. function:: DefaultStreams.set_configured_stream(media_class, node_name, stream_name, callback)

   Binds :c:func:`wp_default_streams_set_configured_stream`

   Sets the configured default stream of the given media class. Passing nil as
   *node_name* clears it.

   :param string media_class: "Audio/Sink", "Audio/Source" or "Video/Source"
   :param string node_name: the name of the node, or nil
   :param string stream_name: the name (port group) of the stream, or nil
   :param function callback: optional, called once the default metadata has
     stored the change, or with an error if the change failed
