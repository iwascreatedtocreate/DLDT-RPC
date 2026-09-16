#pragma once

#include <cstdint>

// the plugin object chromed wants back from InitializeMe.
// layout + vtable slots are reverse engineered, unknown slots are stubs that return 0.
// if a new editor version crashes on load, look here first
namespace dldt::plugin
{
    void BuildVtable();
    void* Initialize(uintptr_t editor, uint32_t pluginIndex, uintptr_t pluginInterface);
}
