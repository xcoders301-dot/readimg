readimg - native vision helper (ARM64) for this STB.

Default (no -c): reads /root/opencode/vision/config
- provider: Groq (free tier, OpenAI-compatible)
- endpoint: https://api.groq.com/openai/v1/chat/completions
- model: qwen/qwen3.8-27b (vision, max 3 images/request, ~2048 tokens/image)
- key_file: /root/opencode/vision/groq.key (chmod 600, do NOT commit/share)

Usage:
  readimg /path/to/image.jpg
  readimg /path/to/image.jpg "prompt"
  readimg -c /root/opencode/vision/config.groq /path/to/image.jpg "prompt"   # explicit groq

Overrides: -c/-e/-m/-k/-K or env VISION_CONFIG/VISION_ENDPOINT/VISION_MODEL/VISION_API_KEY/VISION_KEY_FILE.
Fallback: OpenRouter key is kept at /root/opencode/vision/openrouter.key (best-effort/unstable free pool).
Compat symlink: /usr/local/bin/imgdesc -> readimg.
