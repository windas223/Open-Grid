# Publikacja Open Grid: repo + instalator (Windows)

Repo: `https://github.com/windas223/Open-Grid` (remote `origin` jest już ustawiony w `.git/config`).
Szczegóły zależności i ścieżek: `Docs/Installer_Plan_Windows.md`.

## 0. Jednorazowo: narzędzia

Git nie jest na PATH na tym komputerze. Zainstaluj (albo użyj GitHub Desktop):

```powershell
winget install --id Git.Git -e
```

```powershell
winget install --id JRSoftware.InnoSetup -e
```

## 1. Przed pierwszym publicznym pushem

1. **LICENSE** w katalogu głównym: pełny tekst GNU AGPLv3 (https://www.gnu.org/licenses/agpl-3.0.txt). Bez niego instalator się nie zbuduje (`LicenseFile`).
2. **README.md** (brak): co to jest, zrzut ekranu, link do Releases, jak zbudować ze źródeł, licencja.
3. **Wagi**: każdy build ma `SG_TEMPO_RANK_PUBLIC=1` (od 2026-12-13), więc binarki zawierają tylko publiczne wagi. Plik `Source/Core/SGTempoRankWeights.private.inc` jest w `.gitignore`; sprawdź przed commitem, że `git status` go nie pokazuje.
4. **Sprawdź, co trafi do repo** (przed pierwszym commitem):
   ```powershell
   git status --short --ignored
   ```
   Do repo nie powinny trafić: `Output/`, `Backup_*/`, `Builds/*/x64/`, `*.private.inc`, logi, nagrania, próbki z FL Cloud. `.gitignore` to już pokrywa, ale warto rzucić okiem na listę.
5. **Wersja**: od 2026-12-13 wszędzie 0.1.0 (`.jucer`, vcxproj, `resources.rc`, `JuceLibraryCode`). Przy kolejnej wersji zmień ją w Projucerze i zapisz albo popraw te same pliki. Instalator bierze wersję z exe automatycznie.
6. **Strona producenta**: w Projucerze zmień `www.Spectra.com` na adres repo (Project Settings > Company Website). `ManufacturerCode` i `PluginCode` zostaw bez zmian.

## 2. Build wydania

1. Visual Studio: `Builds/VisualStudio2026/Spectra_grid.sln`, konfiguracja **Release EXE | x64**, Build Solution. Kompiluje Standalone + VST3 (to samo co Release, wspólne pliki pośrednie, więc nic nie kompiluje się dwa razy) i na końcu projekt „Open Grid - Installer” uruchamia Inno Setup. Wynik: `Output/Release/` + `Output/Installer/OpenGrid-Setup-<wersja>.exe`. Zwykłe **Release** nie buduje instalatora.
   Uwaga: projekt instalatora i konfiguracja „Release EXE” są dopisane ręcznie do `.sln`; ponowne „Save” w Projucerze nadpisze `.sln` i trzeba je dodać jeszcze raz (plik `Spectra_grid_Installer.vcxproj` zostaje).
2. Instalator bez Visual Studio (to samo, z wiersza poleceń):
   ```powershell
   & "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" Installer\OpenGrid.iss
   ```
   Wynik: `Output/Installer/OpenGrid-Setup-<wersja>.exe`.
3. Suma kontrolna do opisu wydania:
   ```powershell
   Get-FileHash Output\Installer\OpenGrid-Setup-*.exe -Algorithm SHA256
   ```

## 3. Test na czystym systemie

Najprościej w **Windows Sandbox** (Windows 11 Pro/Enterprise) albo na maszynie wirtualnej: zainstaluj, uruchom Standalone, w DAW przeskanuj VST3, odinstaluj.
Na Twoim komputerze: jeśli w `C:\Program Files\Common Files\VST3` leży stara ręczna kopia `Spectra_grid.vst3`, usuń ją. Ma ten sam identyfikator co `Open Grid.vst3`, więc DAW pokaże duplikat.

## 4. Push i GitHub Release

```powershell
git add -A
```

```powershell
git commit -m "Open Grid 0.1.0: public release"
```

```powershell
git push -u origin main
```

```powershell
git tag v0.1.0-alpha
```

```powershell
git push origin v0.1.0-alpha
```

Potem na GitHubie: Releases > Draft a new release > tag `v0.1.0-alpha` (zaznacz Set as a pre-release), załącz `OpenGrid-Setup-<wersja>.exe`, w opisie: co nowego, wymagania (Windows 10/11 x64), SHA256, licencja AGPLv3. Kod źródłowy pod tym samym tagiem spełnia obowiązek udostępnienia źródeł z AGPL.

Repo publiczne: Settings > General > Danger Zone > Change visibility (jeśli jest teraz prywatne).

## 5. Opcjonalnie

- **Podpis cyfrowy**: bez niego SmartScreen ostrzega przy pierwszych pobraniach. Darmowo dla OSS: SignPath Foundation. Podpisujesz exe, `.vst3` i instalator (`SignTool` w Inno: `[Setup] SignTool=...`).
- **Automatyczny build**: GitHub Actions (`windows-latest`, MSBuild + ISCC) przy każdym tagu; w repo jest już `.github/workflows/engine-tests.yml` jako punkt startu.
- **ASIO** w Standalone: ASIO SDK jest też na GPLv3 (zgodne z AGPLv3); wymaga `JUCE_ASIO=1` i ścieżki do SDK.
