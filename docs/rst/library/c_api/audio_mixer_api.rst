.. _audio_mixer_api:

Audio Mixer
===========
.. graphviz::
  :align: center

   digraph inheritance {
      rankdir=LR;
      GObject -> WpObject;
      WpObject -> WpPlugin;
      WpPlugin -> WpAudioMixer;
   }

.. doxygenstruct:: WpAudioMixer

.. doxygengroup:: wpaudiomixer
   :content-only:
