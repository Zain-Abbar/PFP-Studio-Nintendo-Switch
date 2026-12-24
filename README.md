# PFP Studio

Nintendo Switch homebrew that sets any picture as a user's profile picture.
It needs a console running custom firmware such as Atmosphere.

![Customize screen](docs/customize.png)

| Choose a user | Pick a picture | Send from your phone |
| --- | --- | --- |
| ![Users](docs/users.png) | ![Picture grid](docs/pictures.png) | ![Phone upload](docs/phone.png) |

| Position it | Check both shapes | Arabic layout |
| --- | --- | --- |
| ![Crop](docs/crop.png) | ![Confirm](docs/confirm.png) | ![Arabic](docs/arabic.png) |

## Use

1. Copy `PFP-Studio.nro` to `/switch/` on the SD card and open it from the homebrew menu.
2. Choose a user, then a picture. There are three ways to get pictures in:
   - **From your phone:** press X in the picture list and scan the QR code. Your phone and Switch need to be on the same Wi-Fi.
   - Copy JPG, PNG, BMP or GIF files into `/avatars/` on the SD card.
   - Browse to any other folder on the SD card.
3. Position it, customize it if you like, and save.

Buttons, sticks and the touch screen all work.

## Features

- Picture grid with thumbnails
- Zoom out to fit a whole picture on a blurred or coloured background
- 12 filters with adjustable strength, plus brightness and contrast
- 7 borders that look right on the HOME Menu (circle) and in player select (square)
- Text and 48 emoji that you can place anywhere
- "Surprise me" for a random look
- English, Arabic, Spanish, French and German

## Presets and undo

- Every change first copies the current picture to `/avatars/backup/`.
- **Undo:** press X on the user screen to put the last picture back.
- **Presets:** press Y on the user screen to keep the current picture, or press Y
  on the last step to keep the new one. Any user can use them.
- Changing a picture may take a minute or two, and the console may freeze for a bit.

## Network use

The app only uses the network when you ask it to:

- **From phone** runs a small web server while that screen is open. The address contains
  a random key, and the server only accepts pictures. It isn't encrypted, so use your own Wi-Fi.
- **Check for updates** asks GitHub for the latest version number. It never downloads or installs anything.

## Risk

Nintendo can ban consoles that go online with custom firmware or custom
profile pictures. An offline emuMMC is safer.

## Build

Install devkitPro with the `switch-dev` package, then run `make`.

- `source/main.c`: screen, controller and account service calls
- `source/ui.c`: screens and controls
- `source/gfx.c`: drawing, text and emoji
- `source/lang.c`: translations
- `source/net.c`: the web server for "From phone"
- `source/style.c`: filters and borders
- `source/picture.c`: loading, cropping and JPEG encoding

To change the app's icon, replace `icon.jpg` with a 256 x 256 JPG and build again.

## Credits

- Created by [Zain-Abbar](https://github.com/Zain-Abbar)
- Built with [Claude](https://claude.ai) by Anthropic
- [libnx](https://github.com/switchbrew/libnx) by switchbrew and devkitPro
- [stb](https://github.com/nothings/stb) image and font libraries by Sean Barrett and contributors
- [Twemoji](https://github.com/jdecked/twemoji) emoji by Twitter and contributors, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- Noto Sans Arabic by Google, SIL Open Font License
- [QR Code generator](https://github.com/nayuki/QR-Code-generator) by Project Nayuki
- Account service research: [switchbrew.org](https://switchbrew.org) and [nso-icon-tool](https://github.com/impeeza/nso-icon-tool)

PFP Studio is released under the [MIT License](LICENSE).
Licences for the bundled libraries are in [THIRD-PARTY.md](THIRD-PARTY.md).

This is unofficial homebrew. It isn't made or endorsed by Nintendo.
