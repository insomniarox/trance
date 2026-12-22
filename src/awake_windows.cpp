// The screen kept on, on Windows: a state of this thread, which the system
// drops when the thread ends. It holds off the display's and the computer's
// own timers, and the lock that comes with them; a screensaver someone has
// set still starts.
#include "awake.h"

#include <qt_windows.h>

void Awake::ask() {
    SetThreadExecutionState(m_wanted ? ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
}
