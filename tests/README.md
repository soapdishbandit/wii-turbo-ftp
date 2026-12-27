# Host regression tests (no Wii, network or real clients.txt required)

From the repository root, with a desktop C compiler:
```sh
mkdir -p build/cidr-check
cc -std=c11 -O2 -Wall -Wextra -Werror tests/test_client_allowlist.c examples/turboftp/source/client_config.c -o build/cidr-check/test-client
build/cidr-check/test-client build/cidr-check/fixture.txt
cc -std=c11 -O2 -Wall -Wextra -Werror -Itests/stubs tests/test_client_editor.c examples/turboftp/source/client_editor.c examples/turboftp/source/client_config.c -o build/cidr-check/test-editor
build/cidr-check/test-editor build/cidr-check/ui-fixture.txt
```
Use fresh fixture paths in the ignored build directory. Tests create/remove only those fixtures and their test backups. The UI test uses scripted Wii/NGC buttons and a stub video clock; it is not a real-hardware test. Full Wii builds still use the pinned libogc2 environment in BUILD.md.

The menu test verifies /32 is the default, UP cannot wrap /32 into /1, lowering the prefix explicitly enables /24, and existing saved subnet rules are retained.
