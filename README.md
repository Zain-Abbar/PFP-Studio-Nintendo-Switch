# PFP Studio

Nintendo Switch homebrew that sets any picture as a user's profile picture.
It needs a console running custom firmware such as Atmosphere.

![Customize screen](docs/customize.png)

| Choose a user | Pick a picture | Position it |
| --- | --- | --- |
| ![Users](docs/users.png) | ![Pictures](docs/pictures.png) | ![Crop](docs/crop.png) |

## Use

1. Copy `PFP-Studio.nro` to `/switch/` on the SD card.
2. Put JPG, PNG, BMP or GIF files in `/avatars/` (the app creates this folder the first time it runs).
   You can also browse to any other folder on the SD card from the Pictures tab.
3. Open the app from the homebrew menu, then choose a user and a picture. Position it and save.

## Filters and borders

After cropping, the Customize screen offers filters and borders with a choice of
colour and size. Borders fill the square around a round window, so they look
right on the HOME Menu (circle) and in player select (square). To restyle a
preset or backup, choose it and press X.

## Presets and undo

- Changing a picture may take a minute or two, and the console may freeze for a bit.
- Every change first copies the current picture to `/avatars/backup/`.
- **Undo:** press X on the user screen to put the last picture back.
- **Older backups:** use L and R in the picture list to reach the Backups tab.
- **Presets:** press Y on the user screen to keep the current picture, or press Y
  after cropping to keep the new one. They are in the Presets tab and in
  `/avatars/presets/`, and any user can use them.
- Press - to delete a preset or backup.

## Risk

Nintendo can ban consoles that go online with custom firmware or custom
profile pictures. An offline emuMMC is safer.

## Build

Install devkitPro with the `switch-dev` package, then run `make`.

- `source/main.c`: screen, controller and account service calls
- `source/ui.c`: screens and drawing
- `source/style.c`: filters and borders
- `source/picture.c`: loading, cropping and JPEG encoding

To change the app's icon, replace `icon.jpg` with a 256 x 256 JPG and build again.

## Credits

- Created by [Zain-Abbar](https://github.com/Zain-Abbar)
- Built with [Claude](https://claude.ai) by Anthropic
- [libnx](https://github.com/switchbrew/libnx) by switchbrew and devkitPro
- [stb](https://github.com/nothings/stb) image and font libraries by Sean Barrett and contributors
- Account service research: [switchbrew.org](https://switchbrew.org) and [nso-icon-tool](https://github.com/impeeza/nso-icon-tool)

PFP Studio is released under the [MIT License](LICENSE).
Licences for the bundled libraries are in [THIRD-PARTY.md](THIRD-PARTY.md).

This is unofficial homebrew. It isn't made or endorsed by Nintendo.
