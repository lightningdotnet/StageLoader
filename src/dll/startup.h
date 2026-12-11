// Runs once the IL2CPP runtime is initialized (on the thread that called il2cpp_init).
#pragma once

namespace startup {

// Binds the runtime API, resolves game symbols and installs hooks. Safety hooks go in first and
// are all-or-nothing: if any fails, everything is rolled back and no custom songs appear.
void run();

}  // namespace startup
