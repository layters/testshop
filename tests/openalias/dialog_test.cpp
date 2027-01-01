// Offline Qt 5.15 suite with fake wallet and network, from the repository root:
// cmake -S tests/openalias -B build/openalias -DNEROSHOP_BUILD_GUI=ON
// cmake --build build/openalias
// (cd build/openalias && QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ctest --output-on-failure)
#include <QtQuickTest/quicktest.h>

QUICK_TEST_MAIN(openalias)
