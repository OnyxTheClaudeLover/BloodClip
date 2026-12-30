// Embeds an .ico and version info as resources: seticon app.exe icon.ico version.res-less (uses UpdateResource).
#include <windows.h>
#include <stdio.h>
#pragma pack(push, 2)
typedef struct { BYTE w, h, c, r; WORD planes, bits; DWORD size; DWORD off; } E;
typedef struct { BYTE w, h, c, r; WORD planes, bits; DWORD size; WORD id; } G;
#pragma pack(pop)
int main(int n, char **v) {
    if (n < 3) return 2;
    FILE *f = fopen(v[2], "rb"); if (!f) return 3; fseek(f, 0, SEEK_END); long z = ftell(f); rewind(f); BYTE *d = malloc(z); fread(d, 1, z, f); fclose(f);
    WORD c = *(WORD *)(d + 4); E *e = (E *)(d + 6); BYTE g[6 + 32 * sizeof(G)]; memcpy(g, d, 6); G *o = (G *)(g + 6);
    HANDLE h = BeginUpdateResourceA(v[1], FALSE); if (!h) return 4;
    for (WORD i = 0; i < c && i < 32; i++) { memcpy(&o[i], &e[i], 12); o[i].id = i + 1; if (!UpdateResourceA(h, (LPCSTR)RT_ICON, MAKEINTRESOURCEA(i + 1), 1033, d + e[i].off, e[i].size)) return 5; }
    if (!UpdateResourceA(h, (LPCSTR)RT_GROUP_ICON, MAKEINTRESOURCEA(1), 1033, g, 6 + c * sizeof(G))) return 6;
    return EndUpdateResourceA(h, FALSE) ? 0 : 7;
}
