#pragma once
// Command line front end. Returns -1 when the arguments are not a CLI command
// (the GUI should start), otherwise the process exit code.
int runCli(int argc, char **argv);
