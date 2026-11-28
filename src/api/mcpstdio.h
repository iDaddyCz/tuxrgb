#pragma once
// `tuxrgb mcp`: an MCP server on stdin/stdout for agents that start their tools as a command.
// It forwards each message to the running TuxRGB's /mcp endpoint (starting TuxRGB if needed).
int runMcpStdio(int argc, char **argv);
