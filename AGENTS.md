# Agent Rules

Rules for any AI agent working in this repository (Kilo, Claude, Cursor, Codex, etc.).

## Language

- All source code, identifiers, and documentation written by agents must be in English.
- Git commit messages must be in English.
- User-facing conversation may be in the user's language.

## Comments

- Do not add new comments to the code.
- The only allowed comments are copyright/license headers at the top of a file when required by this section.
- Do not remove or rewrite existing copyright headers.
- Do not add explanatory comments, TODOs, FIXMEs, or change notes.

## Copyright

This project is MIT-licensed and derives from NVIDIA Donut. Follow these rules:

### New files (original code, no prior copyright)

- Add this header at the top of new source files (C++, headers, shaders, CMake when appropriate):

```text
/*
 * Copyright (c) 2026, Ignacio Peralta. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */
```

- For project-original files that are not distributed as standalone software (e.g. sample entry points), a single line is enough: `// Copyright (c) 2026, Ignacio Peralta. All rights reserved.`
- Match comment style to the language: `/* */` for C/C++/HLSL, `//` where the file already uses line comments.

### Files derived from Donut / NVIDIA (or other upstream)

- **Never remove** existing copyright or license notices (NVIDIA, Microsoft, Omar Cornut, etc.).
- MIT requires the original notices to stay on substantial portions.
- When you make meaningful changes to such a file, you **may** (and should for substantial work) add your copyright **after** the existing headers, without touching them:

```text
/*
 * Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
 * ... existing MIT block unchanged ...
 */

/*
 * Copyright (c) 2026, Ignacio Peralta. All rights reserved.
 *
 * Permission is hereby granted, free of charge, ...
 */
```

- Dual copyright is legal under MIT: keep the upstream notice, add yours for your contributions. Do not merge both into one altered line that rewrites NVIDIA's notice.
- Trivial edits (typo, one-line fix) do not require adding your copyright; optional.
- Do not put your copyright alone on a file that still contains substantial NVIDIA/Donut code.

### Third-party

- Do not modify `engine/thirdparty/` (and similar vendored trees) or their license headers.

## Git

- Commit messages: English, imperative mood, concise subject (e.g. `Fix material editor crash on open`).
- Do not commit unless the user explicitly asks.
- Do not commit build artifacts, logs, secrets, or generated files (see `.gitignore`).

## Codebase

- Language: C++17. Build system: CMake. Shaders: HLSL via ShaderMake/NVRHI.
- Preserve existing style (naming, formatting, include order) of the file being edited.
- Do not reformat unrelated code.
- Dependencies are vendored under `engine/thirdparty/` and related paths. Do not modify third-party code unless the user asks.
- Keep existing license headers intact; see **Copyright** for how to add yours on modified files.
- Prefer small, focused changes. Do not refactor beyond the task.

## Verification

- After non-trivial changes, build when possible:
  - `cmake -S Donut-Samples -B build`
  - `cmake --build build -j8`
- Do not claim success if the build fails; report the error.

## Scope

- Stay within the requested task. Do not expand scope without asking.
- Do not create documentation files unless the user asks.
