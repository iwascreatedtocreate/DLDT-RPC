#include "Plugin.h"
#include "Log.h"
#include "RpcService.h"
#include "Util.h"

#include <cstring>

namespace dldt::plugin
{
    namespace
    {
        constexpr size_t kObjectSize = 0x1000;
        constexpr size_t kVtableSlots = 64;

        // offsets inside the editor's plugin object (reversed, dont touch unless the editor changes)
        constexpr size_t kEditorOffset = 0x48;
        constexpr size_t kInterfaceOffset = 0x50;
        constexpr size_t kServiceOffset = 0x58;
        constexpr size_t kCodeOffset = 0x60;

        // vtable slots the editor actually calls
        constexpr size_t kSlotDestructor = 0;
        constexpr size_t kSlotLoad = 8;
        constexpr size_t kSlotCommand = 12;
        constexpr size_t kSlotPluginCode = 16;

        void* g_vtable[kVtableSlots] = {};
        alignas(16) uint8_t g_object[kObjectSize] = {};
        uint32_t g_pluginCode = 0;

        intptr_t __fastcall Stub0() { return 0; }
        intptr_t __fastcall Stub1(void*) { return 0; }
        intptr_t __fastcall Stub2(void*, uintptr_t) { return 0; }
        intptr_t __fastcall Stub3(void*, uintptr_t, uintptr_t) { return 0; }
        intptr_t __fastcall Stub4(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t) { return 0; }

        intptr_t __fastcall PluginLoad(void*)
        {
            log::Info(L"Plugin load callback");
            rpc::Start();
            return 1;
        }

        intptr_t __fastcall PluginCode(void*)
        {
            return static_cast<intptr_t>(g_pluginCode);
        }

        template <typename T>
        void WriteField(size_t offset, T value)
        {
            static_assert(sizeof(T) <= 8, "plugin object fields are at most 8 bytes");
            std::memcpy(g_object + offset, &value, sizeof(value));
        }
    }

    void BuildVtable()
    {
        for (void*& entry : g_vtable)
            entry = reinterpret_cast<void*>(&Stub4);
        g_vtable[kSlotDestructor] = reinterpret_cast<void*>(&Stub2);
        g_vtable[1] = reinterpret_cast<void*>(&Stub1);
        g_vtable[2] = reinterpret_cast<void*>(&Stub1);
        for (size_t slot = 3; slot <= 6; ++slot)
            g_vtable[slot] = reinterpret_cast<void*>(&Stub0);
        g_vtable[kSlotLoad] = reinterpret_cast<void*>(&PluginLoad);
        g_vtable[kSlotCommand] = reinterpret_cast<void*>(&Stub3);
        g_vtable[kSlotPluginCode] = reinterpret_cast<void*>(&PluginCode);
    }

    void* Initialize(uintptr_t editor, uint32_t pluginIndex, uintptr_t pluginInterface)
    {
        // added parens, this was `pluginIndex & 0x3F | 0x40` before. worked but scary
        g_pluginCode = ((pluginIndex & 0x3Fu) | 0x40u) << 8;

        std::memset(g_object, 0, sizeof(g_object));
        WriteField<void**>(0, g_vtable);
        WriteField<uintptr_t>(kEditorOffset, editor);
        WriteField<uintptr_t>(kInterfaceOffset, pluginInterface);
        WriteField<uintptr_t>(kServiceOffset, 0);
        WriteField<uint32_t>(kCodeOffset, g_pluginCode);

        // fixed: used to print "0x" + decimal lol
        log::Info(L"InitializeMe editor=" + ToHex(editor) + L" pluginIndex=" + std::to_wstring(pluginIndex) +
            L" interface=" + ToHex(pluginInterface));
        if (editor == 0 || pluginInterface == 0)
            log::Warn(L"Editor passed a null pointer to InitializeMe; this editor version may not be supported");
        return g_object;
    }
}
