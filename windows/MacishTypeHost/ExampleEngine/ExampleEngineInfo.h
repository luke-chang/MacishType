#pragma once

namespace MacishType::Windows {

// What the host and the settings app both know of the native engine.
inline constexpr char c_ExampleEngineId[] = "example";
inline constexpr char c_ExampleEngineName[] = "Example";
inline constexpr char c_ExampleEngineLabel[] = "例";
inline constexpr bool c_ExampleEngineAssociatedModeDefault = true;
// Release builds leave the engine out.
#ifdef MACISHTYPE_NO_EXAMPLE_ENGINE
inline constexpr bool c_HasExampleEngine = false;
#else
inline constexpr bool c_HasExampleEngine = true;
#endif

} // namespace MacishType::Windows
