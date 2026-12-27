# Adaptive QA

Run Full QA and Parallel Deep DSP QA retain all four sample rates and five
buffer sizes. After eight warm-up blocks, the initial counts for 16, 64, 256,
1024 and 2048 samples are 256, 256, 128, 32 and 16 callbacks, respectively.

NaN/Inf or a measured peak of at least 80% of the callback budget extends the
same run to 256 callbacks without resetting DSP state. Deep DSP checks finite
output only in this matrix. Full QA also checks timing. The 80% trigger does
not change the actual deadline. P99 is reported only for 100 or more timings.

Stress QA runs the full suite with 256 callbacks per pair. Use it for rare
events and longer tails that a shorter pass can miss. Isolate CPU timing
works with both Full and Stress. Checkpoints retain their original profile.
Rebuild the matching standalone helper and plugin.
