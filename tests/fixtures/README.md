# Synthetic legacy gameplay fixture

`stationary-v1.payload.gz` is a synthetic checkpoint body built by `tests/checkpoint_test.c`. It contains no personal save data, game code or assets. It represents the four required version-1 sections of a stationary record. `make test-game` compares the current canonical stationary encoder against these bytes and runs semantic validation separately.
