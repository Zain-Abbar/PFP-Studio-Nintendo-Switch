// Files built into the app.
    .section .rodata.assets, "a"
    .global asset_arabic, asset_arabic_end, asset_emoji, asset_emoji_end
    .balign 16
asset_arabic:
    .incbin "arabic.ttf"
asset_arabic_end:
    .balign 16
asset_emoji:
    .incbin "emoji.png"
asset_emoji_end:
    .balign 16
