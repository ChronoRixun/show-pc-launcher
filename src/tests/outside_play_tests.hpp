#pragma once

// The test executable as a stand-in for an outside game's program ("--game=..." as its first argument).
int outside_program(int argc, wchar_t** argv);
// The same for the server such a program can bring along ("--outside-server=read" or "--outside-server=run").
int outside_server_program(int argc, wchar_t** argv);
