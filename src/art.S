/* P6 pixel data, linked into the executable for standalone launches. */
.section .rodata
.global sk_cells
sk_cells:
    .incbin "assets/cells.ppm", 15
.global sk_compass
sk_compass:
    .incbin "assets/compass.ppm", 13
.global sk_copper
sk_copper:
    .incbin "assets/copper.ppm", 13
.global sk_cover
sk_cover:
    .incbin "assets/cover.ppm", 14
.global sk_flats
sk_flats:
    .incbin "assets/flats.ppm", 15
.global sk_forge
sk_forge:
    .incbin "assets/forge.ppm", 15
.global sk_pin
sk_pin:
    .incbin "assets/pin.ppm", 13
.global sk_steel
sk_steel:
    .incbin "assets/steel.ppm", 13
.section .note.GNU-stack,"",@progbits
