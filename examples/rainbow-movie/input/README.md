# input/

Put the movie to convert here: an `.mp4`, `.mkv`, `.mov` or `.webm` (anything ffmpeg
decodes works through `make INPUT=path`). `make` in `examples/rainbow-movie` takes the
first such file in name order; with none here it generates a 12-second test clip.

Files here are ignored by Git (see `.gitignore`): your videos are never committed.
Make cannot handle spaces in a path: rename the file or link it (`ln -s "My Movie.mkv" movie.mkv`).
