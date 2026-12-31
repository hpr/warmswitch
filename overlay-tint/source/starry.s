// Embeds starry_640x507.rgb (raw RGB888) as _binary_starry_640x507_rgb_start.
	.section .rodata.starry, "a"
	.global _binary_starry_640x507_rgb_start
	.global _binary_starry_640x507_rgb_end
	.align 4
_binary_starry_640x507_rgb_start:
	.incbin "/work/warmswitch/overlay-tint/source/starry_640x507.rgb"
_binary_starry_640x507_rgb_end:
