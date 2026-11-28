# itch.io 掲載用テキスト (コピペ用)

---

## Title
Unreal MCP Pro - AI-Powered Unreal Engine 5 Development Plugin

## Short Description (for itch.io tagline)
Control Unreal Engine 5 with AI assistants via Model Context Protocol. 202 tools for actors, materials, blueprints, lighting, and more.

## Tags (for itch.io)
unreal-engine, ue5, ai, mcp, model-context-protocol, gamedev, editor-plugin, blueprint, level-design, claude, tools

---

## Description (HTML/Markdown for itch.io page body)

### What is Unreal MCP Pro?

Unreal MCP Pro is a C++ editor plugin + TypeScript MCP server that lets AI assistants (Claude, GPT, etc.) directly control Unreal Engine 5.7+ (verified on 5.8) through the Model Context Protocol.

**202 tools across 39 categories** — covering nearly every aspect of UE5 development.

### What can it do?

- **Level Design** — Spawn actors, set transforms, assign materials, build scenes via natural language
- **Blueprint Automation** — Create Blueprints, compile, add components, set variables
- **Material System** — Create materials/instances, set parameters, assign to actors
- **Lighting & Rendering** — Add lights, configure Lumen/Nanite/Virtual Shadow Maps
- **Animation** — Import animations, create AnimBP, blend spaces, montages
- **Niagara & VFX** — Create particle systems, set parameters
- **Sequencer** — Create level sequences, add tracks, keyframes
- **Landscape & Foliage** — Terrain creation, sculpting, foliage painting
- **Full Editor Control** — PIE play/stop, viewport capture, console commands, undo/redo
- **And much more** — Physics, navigation, PCG, UI widgets, audio, AI, testing...

### How it works

```
AI Assistant (Claude/GPT)
    ↕ MCP Protocol (stdio)
MCP Server (Node.js/TypeScript)
    ↕ WebSocket (JSON-RPC 2.0)
UnrealMCPPro Plugin (C++)
    ↕ Unreal Editor API
Unreal Engine 5.7+
```

### Links

- **Plugin (Public/Free):** https://github.com/youichi-uda/unreal-mcp-pro-plugin
- **MCP Server:** included in the itch.io download
### Requirements

- Unreal Engine 5.7+ (verified on 5.8)
- Node.js 18+
- A compatible MCP client (Claude Code, Claude Desktop, etc.)

### License

MIT License — free for personal and commercial use.
