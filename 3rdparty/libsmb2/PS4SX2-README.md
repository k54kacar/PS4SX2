# libsmb2 (vendored for PS4SX2)

- Upstream: https://github.com/sahlberg/libsmb2
- Commit: e839cf013fdb4ddd592cb6f911ed088029bd66bb (2026-12-05)
- Licence: the library (lib/, include/) is LGPL-2.1-or-later, see COPYING and LICENCE-LGPL-2.1.txt.
- Copied: COPYING, LICENCE-LGPL-2.1.txt, include/, lib/*.c, lib/*.h, lib/sources.cmake. Not copied: the
  other platform ports, utils, examples and libdcerpc.
- Unmodified. The PS4 build (ps4/vm/CMakeLists.txt, target ps4_smb2) adds its configuration in
  ps4/compat/libsmb2/config.h and a few compiler definitions.
