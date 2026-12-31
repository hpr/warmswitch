// Embeds starry_640x507.rgb (raw RGB888) as _binary_starry_640x507_rgb_start.
// Path is relative to the assembler's working directory (the build dir, one level
// below overlay-tint/), so it resolves as ../source/starry_640x507.rgb in CI and locally.
	.section .rodata.starry, "a"
	.global _binary_starry_640x507_rgb_start
	.global _binary_starry_640x507_rgb_end
	.align 4
_binary_starry_640x507_rgb_start:
	.incbin "../source/starry_640x507.rgb"
_binary_starry_640x507_rgb_end:
