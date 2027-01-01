![Liquid Windows](assets/liquid.jpg)

# Liquid Windows

Turns the window frames and the taskbar of Windows 11 into liquid glass: clear in the middle, bending what lies behind it at the edges, with a bright rim. It is drawn by Windows' own compositor on the graphics card, so there is no extra window on top of the others.

The picture above is a drawing made with the same code that runs inside Windows, not a screenshot.

**[Download LiquidWindows.exe](https://github.com/Lomonimus02/liquid-windows/releases/download/v0.1.0/LiquidWindows.exe)** (test version 0.1.0)

> [!WARNING]
> **This is a first test version. It has not been tried on a real Windows yet.** It changes how Windows draws the screen, so save your work first and only try it on a computer you can afford to restart.

## What it does

- **Windows:** title bars and frames become glass. Apps that use the newer Windows look (File Explorer, Settings, Notepad) become glass all over.
- **Taskbar:** becomes a floating bar of glass.
- **Light and dark:** follows each window.
- **Small:** one 1.5 MB file. All the glass on a 3200 × 2160 screen took 0.2 ms per frame in the drawing test on the computer it was written on. Nothing is redrawn while nothing changes.

## Using it

Open `LiquidWindows.exe` and turn the switch on. Windows asks for permission once, to install it. **Frost** and **Opacity** change the glass straight away.

| Keys | |
| --- | --- |
| <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>G</kbd> | turns it on or off |
| <kbd>Ctrl</kbd>+<kbd>Win</kbd>+<kbd>Shift</kbd>+<kbd>Q</kbd> | emergency stop: the screen blinks and the glass is gone |

- The window does not stay open in the background. A small service keeps the glass going.
- On the first start it downloads Microsoft's public symbol files for your exact version of Windows, and again after a Windows update. That needs the internet.
- If Windows' compositor falls over shortly after the glass starts, it asks before it tries again.
- **Remove** in the window, or *Installed apps* in Settings, takes everything away.
- Some online games do not allow programs that change Windows' compositor. Turn it off before you play those.

It needs 64-bit Windows 11 (builds 22000 to 27999) and cannot run next to the original OpenGlass.

The file is not signed, so Windows may show a blue "protected your PC" box: press **More info**, then **Run anyway**.

### If something goes wrong

1. Press <kbd>Ctrl</kbd>+<kbd>Win</kbd>+<kbd>Shift</kbd>+<kbd>Q</kbd>.
2. If a box with Abort, Retry and Ignore comes up, press **Abort**.
3. If the screen stays black even after a restart, start Windows in Safe Mode and delete the folder `C:\Program Files\Liquid Windows`.

## Building it

You need Python 3.11 or newer and the C++ compiler from the Visual Studio Build Tools. Everything else is fetched into a folder called `toolbox`.

```powershell
python Scripts/toolbox.py        # once
python Scripts/quickbuild.py     # makes toolbox\out\LiquidWindows.exe
```

Two tests work without installing anything:

```powershell
python Scripts/quickbuild.py test
toolbox\out\LiquidTest.exe picture.jpg folder    # draws a desktop into pictures, checks redrawing and speed
toolbox\out\TaskbarTest.exe                      # tries the taskbar part on a made-up, hidden taskbar
```

| Folder | |
| --- | --- |
| `OpenGlass/Liquid*` | the glass itself |
| `LiquidTaskbar/` | hides the taskbar's own background, and gives it back when the service ends |
| `LiquidWindows/` | the app with the switch, and the installing |
| `LiquidTest/` | the two tests |

## Credits

Liquid Windows is a modified version of **[OpenGlass](https://github.com/ALTaleX531/OpenGlass)** by ALTaleX531 and [contributors](CONTRIBUTORS.md), which does the hard part: working safely inside Windows' compositor. Its own introduction is in [README.OpenGlass.md](README.OpenGlass.md). Please do not report problems with this version to them.

Changed here since January 2027: the way the glass is drawn, the taskbar, the app and the build. The same licence applies: [GPL-3.0](LICENSE.txt).
