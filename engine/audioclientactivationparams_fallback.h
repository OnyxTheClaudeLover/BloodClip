// AUDIOCLIENT_ACTIVATION_PARAMS for process loopback, absent from older MinGW headers.
#pragma once
struct BcLoopbackParams { DWORD type; struct { DWORD pid; DWORD mode; } p; }; // type 1 = process loopback, mode 0 = include tree
