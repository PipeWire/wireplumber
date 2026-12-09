.. _stream_manager_api:

Stream Manager
==============
.. graphviz::
  :align: center

   digraph inheritance {
      rankdir=LR;
      GObject -> WpObject;
      WpObject -> WpPlugin;
      WpPlugin -> WpStreamManager;
   }

.. doxygenstruct:: WpStreamManager

.. doxygengroup:: wpstreammanager
   :content-only:
