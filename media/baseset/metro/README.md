# Metro graphics

Run `python3 media/baseset/metro/generate.py` at the repository root to
regenerate `media/baseset/metro.grf`. The artwork is defined in the script
under the same GPL v2 licence as OpenTTD. No external art, Python packages
or GRF compiler are required. Commit the generated file so all builds can
install it directly.

The file holds indexed, normal-zoom GRF v1 sprites in the DOS palette.
Zero is transparent. Keep the order and count in sync with
src/metro_sprites.h. This is a client base resource and does not need
activation in NewGRF settings.
