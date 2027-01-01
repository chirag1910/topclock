# TopClock

A small notch at the top of your Windows screen that shows the time, date and battery.

## Use

Right-click the notch:

- **Hide / Show**: shrink it to a thin bar, and bring it back.
- **Display**: turn time, date or battery on and off.
- **Theme**: Solid, Mica, Acrylic or Glass.
- **Quit TopClock**

It follows your Windows time and date formats, slides away while an app is full screen, and starts with Windows when installed.

**Glass** bends and blurs whatever is behind the notch. To do that it reads that part of the screen, so while Glass is
selected the notch does not appear in screenshots or screen recordings.

## Install

Run `TopClock-Setup-x.y.z.exe` from the [releases page](https://github.com/chirag1910/topclock/releases). It needs no
administrator rights and nothing else to be downloaded.

## Build

Install [Zig](https://ziglang.org) 0.17.1, then:

```powershell
./build.ps1
```

Pushing a tag such as `v1.0.0` builds the installer on GitHub and publishes it as a release.
