#pragma once
// The folder Vane keeps presets, profiles and settings in, under the user's application data folder
// (~/Library/Vane on macOS) and, for takes, the Music folder. CMake sets it (VANE_DATA_FOLDER, "Identity" in
// CMakeLists.txt) so that a variant built under another name keeps its own; "Vane" otherwise.
#ifndef VANE_DATA_FOLDER
 #define VANE_DATA_FOLDER "Vane"
#endif
