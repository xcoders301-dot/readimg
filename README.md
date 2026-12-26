# readimg

Small native (C, aarch64-friendly) vision helper for this STB. It sends a local image to an OpenAI-compatible chat-completions endpoint (default: Groq `qwen/qwen3.8-27b`) and prints the description.

## Build
```sh
gcc -O2 -Wall -Wextra -o readimg readimg.c -ldl
```

## Usage
```sh
readimg /path/to/image.jpg
readimg /path/to/image.jpg "Describe this image briefly"
readimg -c config.groq.example /path/to/image.jpg "prompt"
```

Config is read from `-c` / `VISION_CONFIG` or `./config` / `/root/opencode/vision/config`. See `config.example` and `README.txt`. Keep API keys out of git (`*.key` ignored).
