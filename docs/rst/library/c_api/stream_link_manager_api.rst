.. _stream_link_manager_api:

Stream Link Manager
===================
.. graphviz::
  :align: center

   digraph inheritance {
      rankdir=LR;
      GObject -> WpObject;
      WpObject -> WpPlugin;
      WpPlugin -> WpStreamLinkManager;
   }

.. doxygenstruct:: WpStreamLinkManager

.. doxygengroup:: wpstreamlinkmanager
   :content-only:
