# MPC Track Mixer

Плагин для **MPC-HC**, который играет несколько звуковых дорожек одного файла одновременно. Например, игровой звук и микрофон в клипах NVIDIA или OBS. Ничего не перекодирует и не создаёт лишних файлов.

*English below.*

![Громкости дорожек у регулятора громкости MPC-HC](docs/popup.png)

## Возможности

- **Режимы** в меню MPC-HC *Воспроизведение → Фильтры → Track Mixer* (или *Фильтры* в контекстном меню):
  - **Выкл**;
  - **Смешивать все**;
  - **Смешивать выбранные**. Галочками ниже выбирается, какие дорожки идут в микс.
- **Громкость каждой дорожки.** Когда смешивание включено, наведите курсор на регулятор громкости MPC-HC, и над ним появятся ползунки всех дорожек:
  - перетаскивание меняет громкость (0–200 %);
  - колёсико меняет её с шагом 5 %;
  - двойной клик возвращает 100 %;
  - клик по названию включает или выключает дорожку.
- **Громкость запоминается по названию дорожки.** «Microphone» на 70 % будет на 70 % и в следующих клипах.
- **Режим запоминается для каждого файла.** Он хранится в самом файле, в альтернативном потоке NTFS `:MPCTrackMixer`, размером в несколько байт. Отдельных файлов не появляется, дата изменения файла не меняется. Поток переносится вместе с файлом в пределах NTFS.
- **Режим по умолчанию для папок.** Например, «D:\Записи → Смешивать все». Папки добавляются кнопкой или перетаскиванием из проводника.
- **Последний выбранный режим** применяется к файлам, для которых нет ни своего режима, ни правила папки.
- **Окно настроек** (пункт *Настройки…* в том же меню): режим, дорожки и громкости текущего файла, а также список папок. Видео при этом не останавливается.

![Окно настроек](docs/settings.png)

## Как это работает

MPC-HC (через LAV Splitter) в каждый момент отдаёт только одну звуковую дорожку. Track Mixer встаёт в цепочку после звукового декодера. Остальные дорожки он декодирует сам: тем же LAV Splitter и LAV Audio, но в отдельном невидимом графе на каждую дорожку. Готовый звук подмешивается к основной дорожке с точностью до сэмпла, в том числе после перемотки. Декодеры те же, что у плеера, поэтому порядок дорожек и тайминг совпадают с плеером, и поддерживаются все форматы LAV.

Если LAV Filters не зарегистрированы в системе, используется Media Foundation. Его задержка декодера выравнивается по основной дорожке автоматически.

## Требования

- Windows 10/11 x64, MPC-HC x64 2.x ([clsid2/mpc-hc](https://github.com/clsid2/mpc-hc)), например из K-Lite Codec Pack.
- Зарегистрированные LAV Filters: в K-Lite они уже есть, иначе установите [LAV Filters](https://github.com/Nevcairiel/LAVFilters/releases). Без них работает запасной путь через Media Foundation (AAC, MP3, FLAC и другие форматы Windows).

## Установка

**В один клик.** Скачайте `MPC-Track-Mixer-1.0.0-Setup.exe` со страницы [Releases](../../releases) и запустите. Плагин ставится только для вашего пользователя и без прав администратора. Если MPC-HC открыт, установщик попросит его закрыть. В конце появится окно «MPC Track Mixer установлен».

Файл не подписан, поэтому Windows может показать «Windows защитила ваш компьютер». В этом случае нажмите *Подробнее → Выполнить в любом случае*.

Удаление: *Параметры → Приложения → Установленные приложения → MPC Track Mixer → Удалить*.

**Вручную.** Архив `MPC-Track-Mixer-1.0.0.zip` содержит:
- фильтры `x64\TrackMixer.ax` и `x86\TrackMixer.ax`;
- инструкцию `INSTALL.txt`;
- скрипты `install.cmd` и `uninstall.cmd`, которые можно открыть и прочитать.

Ставится скриптом или прямо в MPC-HC: *Вид → Настройки → Внешние фильтры → Добавить фильтр… → Обзор* → выберите `TrackMixer.ax` → отметьте «Предпочитать».

**Для администраторов.** Тихая установка: `MPC-Track-Mixer-1.0.0-Setup.exe /silent`. Тихое удаление: `"%LOCALAPPDATA%\MPC Track Mixer\uninstall.exe" /uninstall /silent`.
## Сборка

Нужны Visual Studio 2022 или Build Tools с компонентом «Разработка классических приложений на C++» и Windows SDK.

```powershell
.\build.bat            # x64 → bin\x64\TrackMixer.ax и bin\x64\harness.exe
.\build.bat x86        # 32-битная версия для MPC-HC x86
.\make-release.ps1     # обе версии, установщик и архив → dist\
```

Релиз на GitHub: поменяйте версию в `setup\setup.h` и `src\TrackMixer.rc`, затем отправьте тег `vX.Y.Z`. GitHub Actions соберёт установщик и архив и опубликует их сам.

## Отладка и тесты

- `TRACKMIXER_LOG=C:\путь\log.txt` перед запуском MPC-HC включает журнал: найденные дорожки, способ декодирования, перемотки.
- `bin\x64\harness.exe <TrackMixer.ax> <файл> <out.wav> <режим 0|1|2> [секунда_перемотки] [menu|soloN|toggleN]` прогоняет файл через фильтр без плеера и пишет результат в WAV. Проверка синхронизации: сделайте файл, где вторая дорожка равна первой с обратным знаком, и смешайте их. При точном совпадении получается тишина.
- `tests\offset.py test.wav reference.wav` показывает сдвиг между двумя записями в сэмплах.

## Лицензия

MIT, см. [LICENSE](LICENSE). Включает DirectShow base classes из [microsoft/Windows-classic-samples](https://github.com/microsoft/Windows-classic-samples) (MIT).

---

# MPC Track Mixer (English)

A plugin for **MPC-HC** that plays several audio tracks of one file at the same time. Typical use: game sound plus microphone in NVIDIA or OBS recordings. Nothing is re-encoded and no extra files are created.

## Features

- **Modes** in *Play → Filters → Track Mixer*:
  - **Off**;
  - **Mix all**;
  - **Mix selected**, with a checkbox per track.
- **Per-track volume.** While mixing, hover MPC-HC's volume control and a slider for every track opens above it:
  - drag to set the volume (0–200 %);
  - the wheel changes it in 5 % steps;
  - double-click resets it to 100 %;
  - click a track's name to toggle the track.
- **Volumes are remembered by track name** and applied to tracks with the same name in other files.
- **The mode is remembered per file.** It is stored in the file itself, in an NTFS alternate data stream `:MPCTrackMixer` of a few bytes. The file's timestamps are kept.
- **Default modes per folder.** Add folders with a button or drag them in from Explorer.
- **The last chosen mode** applies to everything else.
- **Settings window** (*Settings…* in the same menu). Video keeps playing while it is open.

## How it works

MPC-HC's splitter outputs only one audio track at a time. Track Mixer sits after the audio decoder and decodes the other tracks itself, with LAV Splitter and LAV Audio in a private graph per track. It then adds them to the main track, sample-accurate, including after seeks. If LAV Filters are not registered, it falls back to Media Foundation and lines up its decoder delay automatically.

## Requirements, install, build

- Windows 10/11 x64, MPC-HC x64 2.x, LAV Filters registered (K-Lite Codec Pack includes them).
- **One-click install:** download `MPC-Track-Mixer-1.0.0-Setup.exe` from [Releases](../../releases) and run it. It installs for the current user without admin rights and confirms with a message box. Remove it in *Settings → Apps → Installed apps*. The file is unsigned, so SmartScreen may ask: *More info → Run anyway*. Silent: `/silent`.
- **Manual install:** `MPC-Track-Mixer-1.0.0.zip` has both filters, `INSTALL.txt` and `install.cmd`. Or add `TrackMixer.ax` under *Options → External Filters* and set it to *Prefer*.
- **Build:** `build.bat` (x64), `build.bat x86`, or `make-release.ps1` for both plus the setup and the zip. Needs VS 2022 or the Build Tools (C++ desktop workload).
- Debug log: set `TRACKMIXER_LOG=<file>` before starting MPC-HC.

## License

MIT. Includes the DirectShow base classes from microsoft/Windows-classic-samples (MIT).
