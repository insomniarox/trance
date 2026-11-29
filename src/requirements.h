#pragma once

// What Trance needs to run, said once. The README says the same, and
// CMakeLists.txt asks for the same Qt; a test holds the three to this, and
// `trance info --json` hands it on to the website.
namespace requirements {

inline constexpr const char *qt = "6.8";
inline constexpr const char *opengl = "3.3";
inline constexpr const char *windows = "11 24H2";

} // namespace requirements
