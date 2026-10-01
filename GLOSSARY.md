# GLOSSARY

Plain-language definitions. Add a term the first time it is used.

## Frame

One still picture of the game, built 30–60+ times per second. Everything you see on screen in a given moment is one frame.

## Draw call

One "please draw this mesh with this shader" request from the game to the graphics card. A frame is thousands of draw calls stacked in order.

## Shader

A small program that runs on the GPU. The game already has hundreds of them; we will replace some, and add a few of our own.

## Vertex shader (VS)

The shader that runs once per vertex (corner of a triangle). It places geometry on screen.

## Pixel shader (PS)

The shader that runs once per pixel (roughly) and decides the colour that gets written. Most visual upgrades live here.

## Compute shader (CS)

A shader that is not tied to drawing triangles. Useful for blurs, AO, and other full-screen work.

## HLSL

High Level Shading Language. The language we write shaders in on DirectX. Files end in `.hlsl` or `.hlsli` (headers).

## DirectX 11 (DX11) / D3D11

The graphics API MGSV uses on PC. Our tools talk to it by sitting in front of `d3d11.dll`.

## Render target

A texture the GPU is currently drawing *into* (the output), as opposed to a texture it is *reading*.

## G-buffer

In a deferred renderer, the scene is first drawn into several render targets that store facts (colour, normals, roughness) instead of the final lit image. Lighting happens in a later pass that reads those buffers.

## Deferred rendering

Draw "what is this surface?" first (the G-buffer), then light it in screen space. Opposite of forward rendering, which lights as you draw each object.

## Shader hash

A fingerprint of a compiled shader. Tools like 3DMigoto identify "replace this exact shader" by hash. Hashes change if the game build changes.

## DLL

A library file (`.dll`) the game loads. DirectX lives in `d3d11.dll`.

## Proxy DLL

A replacement DLL with the same name as a real one. The game loads *us*, we forward most calls to the real library, and we intercept the ones we care about.

## Hooking

Intercepting a function so our code runs first. How graphics mods see the frame. The game also checks for some hooks — that is the Phase 1 "hook check".

## Constant buffer

A small block of numbers the CPU sends to a shader each draw (camera matrices, sun colour, time, and so on).

## Reversed-Z

A way of storing depth where "far" is 0 and "near" is 1 (the opposite of the old 0=near convention). Better precision at long range. Courrèges reported MGSV uses this; still a HYPOTHESIS for our build.

## TAA

Temporal anti-aliasing: blend this frame with last frame, using motion vectors, to smooth jagged edges. Harder than it sounds. Phase 4.

## SSAO / GTAO / HBAO

Screen-space ambient occlusion: darken cracks and contact points using the depth (and often normals) already on screen. The game has SSAO; upgrading it is a Tier 1 goal.

## 3DMigoto

An open-source DX11 wrapper used to hunt, dump, and replace shaders by hash. One of the injection routes we will test in Phase 1.

## ASI / ASI loader

A plugin (`.asi`) loaded by a small loader DLL. Common in GTA-style mods. MGSVFix and some MGSV tools use this shape.

## FOB

Forward Operating Base — MGSV's online mode. **Do not use this mod while playing FOB.**

## Steam verify

Steam → game → Properties → Installed Files → "Verify integrity of game files". Redownloads any file that does not match the official copy. Last-resort rollback.
