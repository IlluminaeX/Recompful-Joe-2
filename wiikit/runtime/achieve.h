// wiikit runtime — Recomp Achievements (RecompLauncher's own system), through the rl-achievements
// library. It does nothing unless RecompLauncher started the game.
#pragma once
#include <string>

extern std::string g_app_version;              // set by the game layer before wiiboot_main

// call once after guest memory exists
void achieve_init(const std::string& version);
void achieve_event(const char* name);        // a named event RecompLauncher's list can map to an achievement
void achieve_save_loaded();
void achieve_state_loaded();                 // a savestate was loaded: unlocks count as Casual from now on
void achieve_disc_file(const std::string& path);   // the first read of a disc file (movies and stage data become events)
void achieve_frame();                        // once per presented frame
