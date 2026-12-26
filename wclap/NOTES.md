# Progrezzor

A WCLAP port of [Progrezzor](https://github.com/travisdk/Progrezzor) by Henrik Juhl (AGPL-3.0, release v1.1.0). It is not an
official build.

Build: `scripts/build-port.sh ../progrezzor` in `circuit-forge`. No submodules are needed.

## What was changed

- The editor is left out with `PROGREZZOR_HEADLESS`: `module.wasm` plays and has no editor, `ui.wasm` holds a second processor that
  is only edited and shown. `onEdit` tells it of every edit, `struct WebSync` is a friend to copy the rest. The piano samples are only
  in the module.
- A loop stops when the host takes its transport away; the original played on.
- Arp and Rhythm start over when the host jumps or loops inside one chord. In the original they fell silent in such a loop, and after
  a jump ahead they played all skipped steps at once.
- A length of `nan` in a damaged state counts as the default length. In the original it flooded the output with notes.
- A page can't drag files into a DAW: a click on the MIDI tile downloads the file instead, and so does Save MIDI. The Folder button is
  off.

## Known

- Controllers and the sustain pedal are not passed on, as in the original: only notes are played.
- Not tested: the page in a native host, learning keys with the mouse, copying the progression as text, and whether the settings kept
  for every project survive a session of the host.

## Licences in the source tree

- The fonts Chakra Petch and Inter are under the SIL Open Font Licence 1.1.
- The piano samples are from the Versilian Community Sample Library (CC0).
