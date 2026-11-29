# Changelog

## 1.0.0-beta.1

- First beta of show-pc launcher, a launcher with one tile per game. It starts with the MLB The Show 23 tile, which has the same Setup, Play, Diamond Dynasty, special-card import, mods and update features as show23-pc 0.2.8. It keeps its own settings.
- Player names take 3 to 16 letters, digits, hyphens or underscores. The game shows a space as X ("RC Tester" became "RCXTester"), so a space is refused with a message, and a saved or imported name with spaces gets underscores instead; Home and Settings say so until a name is saved.
- Import from show23-pc (Settings): copies the show23-pc settings (a list of ordinary settings; never the unpacker program, its approval or the unpacker folder) and adopts its MLB The Show 23 install in place, without moving or changing it. A show23-pc update can ask for the import, which then runs once at the first start. While show23-pc is running, Show 23 Play, Setup and engine and server changes wait.
- Play right after a special-card import or Verify Files starts. When something still runs, Play waits a few seconds for it and then says what it is (card import, Verify Files, Set up, an engine and server change, or another program). The card import shows the day it finished on this PC.
- The special-card import shows its second step, the card pictures: how many of how many and about how long is left, or a moving bar with a runtime whose importer does not count them yet (0.2.9), instead of the last page for many minutes. The Cards panel says what a first import costs: a few minutes with the 1.21 update, about an hour without it.
- The bundled MLB The Show 23 engine names the game and its maker in its Windows file details (Properties > Details and the firewall prompt) and no longer carries the build computer's folders.
