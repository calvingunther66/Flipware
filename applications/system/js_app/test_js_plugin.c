// The `test_js` unit-test plugin (applications/debug/unit_tests). Since mJS moved out of the
// firmware into this app (#119), the unit_tests firmware can no longer export the JS runtime
// to its plugins, so this plugin carries its own copy, like the `js` CLI plugin does: see
// the test_js entry in application.fam. This file only pulls in the test and the unit-test
// glue; the runtime sources are listed in the manifest. Roadmap 1.4 (#41).
#include <applications/debug/unit_tests/tests/common/common.c>
#include <applications/debug/unit_tests/tests/js/js_test.c>
