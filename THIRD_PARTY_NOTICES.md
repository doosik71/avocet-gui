# Third-party notices

The native library statically links Blend2D, AsmJit, LunaSVG and PlutoVG.
Text libraries are linked from the platform packages (Windows uses the static
vcpkg triplet shown in the M3 build instructions). Preserve their license
notices when redistributing the native library or applications that include it.

| Component | Version | License | License text |
| :--- | :--- | :--- | :--- |
| Blend2D | 0.21.2 | Zlib | [third_party/licenses/BLEND2D.md](third_party/licenses/BLEND2D.md) |
| AsmJit (included with Blend2D) | Blend2D 0.21.2 source release | Zlib | [third_party/licenses/ASMJIT.md](third_party/licenses/ASMJIT.md) |
| LunaSVG | v3.5.0 (`83c58df8103dc7dca423dfd824992af94d49bed6`) | MIT | [third_party/licenses/LUNASVG.txt](third_party/licenses/LUNASVG.txt) |
| PlutoVG (included with LunaSVG) | LunaSVG v3.5.0 | MIT | [third_party/licenses/PLUTOVG.txt](third_party/licenses/PLUTOVG.txt) |
| HarfBuzz | Platform package | MIT | [third_party/licenses/HARFBUZZ.txt](third_party/licenses/HARFBUZZ.txt) |
| FreeType | Platform package | FreeType License (FTL) | [third_party/licenses/FREETYPE.txt](third_party/licenses/FREETYPE.txt) |
| Fontconfig (Linux font fallback) | Platform package | MIT-style | [third_party/licenses/FONTCONFIG.txt](third_party/licenses/FONTCONFIG.txt) |

Blend2D source archive SHA-256:
`234ba57a64153c96885a6271f15fdcf6c594ac8cb03adaad19abb8d3b2b533fa`.
