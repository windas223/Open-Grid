# Instalator Windows: zależności i plan (2026-12-13)

Sprawdzone na `Output/Release/Spectra_grid.exe` i `Spectra_grid.vst3` (dumpbin /dependents, MSVC 14.52, toolset v145) oraz w źródłach.

## 1. Co binarka faktycznie ładuje

| Zależność | Stan | Co z tym zrobić |
|---|---|---|
| **MSVC runtime** | Od 2026-12-13 Release jest statyczny (`/MT`, `useRuntimeLibDLL="0"` w .jucer). dumpbin: brak `MSVCP140` / `VCRUNTIME140` / `api-ms-win-crt-*` | Nic. Instalator nie potrzebuje `vc_redist`. (Debug dalej `/MDd`.) |
| Biblioteki systemowe (kernel32, user32, gdi32, d2d1, DWrite, dxgi, d3d11, dcomp, opengl32, winmm, wininet, ws2_32, shlwapi, comctl32, dwmapi, cfgmgr32, imm32, ole32...) | Część Windows 10/11 | Nic. |
| **Vulkan** (`vulkan-1.dll`) | Ładowany dynamicznie tylko z System32 (`SGVulkanCompute.h`), opcjonalny | Nie dołączać; przychodzi ze sterownikiem GPU. Bez niego działa ścieżka CPU. |
| **WebView2** | Nieużywany (brak `JUCE_USE_WIN_WEBVIEW2`, brak `WebBrowserComponent`) | Nic. |
| **ASIO** | `juce_ASIO_windows.cpp` jest w projekcie, ale `JUCE_ASIO` nie jest zdefiniowane, więc ASIO jest wyłączone. Standalone ma WASAPI / DirectSound. | Opcja: ASIO SDK jest od X 2025 także na GPLv3, co jest zgodne z AGPLv3. Włączenie = `JUCE_ASIO=1` + ścieżka do SDK. Decyzja osobna. |
| Pliki danych | Brak wymaganych. Presety fabryczne są wkompilowane (`loadTemplate`), wagi BPM w `.inc`. | Opcjonalnie: `Presets/*.sgpatch` jako przykłady. |
| VST3 bundle | `Spectra_grid.vst3/Contents/x86_64-win/*.vst3` + `Contents/Resources/moduleinfo.json` | Kopiować **cały** folder bundla. |

## 2. Ścieżki instalacji

- Standalone: `{commonpf64}\Open Grid\` (`C:\Program Files\Open Grid\Open Grid.exe`), skrót w menu Start, opcjonalnie na pulpicie.
- VST3: `{commoncf64}\VST3\Open Grid.vst3\` (`C:\Program Files\Common Files\VST3`), standardowa lokalizacja skanowana przez każdy DAW.
- Licencje: `{app}\licenses\` (LICENSE AGPLv3, THIRD_PARTY_NOTICES, licencje Vulkan/SPIR-V, MIT VST3 SDK).
- Opcjonalne komponenty, które aplikacja już rozpoznaje:
  - `C:\ProgramData\Open Grid\Build SDK\` = kopia źródeł (eksport / Build, `BuildSystem.cpp:findSourceRoot`). Dobrze pasuje do AGPL, bo spełnia też obowiązek udostępnienia źródeł.
  - `C:\ProgramData\Open Grid\Toolchain\` = kompilator dla Code/C++ node (`FreeToolchain.cpp`). Lepiej zostawić pobieranie z poziomu aplikacji (rozmiar).
- Dane użytkownika (instalator ich nie tworzy, deinstalator ich nie usuwa): `%APPDATA%\SpectraGrid`, `%APPDATA%\Open Grid`, `%LOCALAPPDATA%\OpenGrid\Toolchain`, `Documents\Spectra Grid`, `Documents\Open Grid Recordings`.

## 3. Licencje do dołączenia

- **AGPLv3** dla całości (JUCE w trybie AGPL). W repo nie ma jeszcze pliku `LICENSE` w root: trzeba dodać pełny tekst. Instalator pokazuje go jako `LicenseFile` (informacyjnie, GPL nie wymaga akceptacji) i podaje link do kodu źródłowego (GPLv3 §6).
- **VST 3 SDK** (MIT): tekst MIT + "VST is a trademark of Steinberg Media Technologies GmbH". Użycie logo VST wymaga osobnej umowy logo Steinberga.
- **Khronos Vulkan-Headers** (Apache-2.0) i **SPIRV-Headers** (MIT): dopisane do `THIRD_PARTY_NOTICES.md`; teksty w `Source/ThirdParty/Vulkan/`.
- **MSVC redist**: wolno go rozprowadzać (lista "Distributable Code" VS 2026).

## 4. Rzeczy do poprawienia przed wydaniem

1. **Wagi BPM**: zrobione. Od 2026-12-13 `SG_TEMPO_RANK_PUBLIC=1` jest w definicjach projektu (.jucer + vcxproj), więc każdy build (także lokalny) używa wag publicznych, mimo że `SGTempoRankWeights.private.inc` leży na dysku. Skrypt instalatora: `Installer/OpenGrid.iss`, instrukcja publikacji: `Docs/Release_Publishing.md`.
2. **Nazwy i wersja**: pliki nazywają się `Spectra_grid.exe` / `.vst3`; `.jucer` ma wersję 20.0.0, a `.vcxproj` / `resources.rc` 16.17.0; strona producenta `www.Spectra.com`, bundle ID `com.Spectra.Spectra_grid`. Dla wydania: `Open Grid.exe`, `Open Grid.vst3`, jedna wersja. **Nie zmieniać** `ManufacturerCode` / `PluginCode` (DAW-y rozpoznają po nich zapisane sesje).
3. **Runtime**: zrobione, Release jest na `/MT` (exe ok. +0,8 MB). Redist niepotrzebny.
4. **Podpis kodu**: bez certyfikatu SmartScreen pokaże ostrzeżenie. Darmowa opcja dla OSS: SignPath Foundation; inaczej Azure Trusted Signing (płatne, tanie).
5. Ikona folderu VST3 (opcjonalnie): `desktop.ini` + `PlugIn.ico` w bundlu, zgodnie z konwencją Steinberga.

## 5. Narzędzie

**Inno Setup 6** (darmowy, skrypt `.iss`, łatwe `[Files]`, `[Run]` dla redistu, wybór komponentów Standalone / VST3 / Build SDK, 64-bit `ArchitecturesInstallIn64BitMode=x64compatible`, dobrze współpracuje z podpisem przez `SignTool`). Alternatywy: WiX v5 (MSI, lepsze do wdrożeń firmowych, trudniejsze), NSIS (więcej pisania).

## 6. Ikona

Źródła w `Resources/Icon/` (`open_grid_icon.svg` dla >= 48 px, `open_grid_icon_small.svg` dla 16-32 px, `open_grid.ico` 16/20/24/32/40/48/64/128/256). Podpięta przez `Builds/VisualStudio2026/icon.ico` + `IDI_ICON1/IDI_ICON2` w `resources.rc`, a w `.jucer` jako `bigIcon` / `smallIcon`, więc ponowny zapis w Projucerze jej nie zgubi. Instalator użyje tego samego `.ico` (`SetupIconFile`).
