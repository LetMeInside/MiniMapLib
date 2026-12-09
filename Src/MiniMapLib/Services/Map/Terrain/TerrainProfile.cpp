// Owns the single client terrain profiling aggregate shared by MiniMap and MiniMapLib.
// Storage is compiled only when the existing development diagnostics are enabled.
#include <MiniMapLib/Services/Map/Terrain/TerrainProfile.h>

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS && defined(MODLOADER_CLIENT_BUILD)
namespace MiniMapTerrainProfile
{
    State StateData{};
    thread_local Record* Current = nullptr;
    thread_local Scope* Top = nullptr;
    thread_local CaptureAdvancementDiagnostics::Scope*
        CaptureAdvancementDiagnostics::Top = nullptr;
    CaptureAdvancementDiagnostics CaptureAdvancement{};
}
#endif
