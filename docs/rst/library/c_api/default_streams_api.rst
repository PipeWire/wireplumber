.. _default_streams_api:

Default Streams
===============
.. graphviz::
  :align: center

   digraph inheritance {
      rankdir=LR;
      GObject -> WpObject;
      WpObject -> WpPlugin;
      WpPlugin -> WpDefaultStreams;
   }

.. doxygenstruct:: WpDefaultStreams

.. doxygengroup:: wpdefaultstreams
   :content-only:
