// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's logo, "ómós", drawn by the GPU from outlines (logo_shapes.hpp): sharp at every screen size, and no picture
// in the manager. The letters fade in, then their fadas light up; after that only the glow behind the fadas moves.

#pragma once

namespace omos::logo {

// Builds the logo's triangles for the output open now; its fade starts at the first Draw.
void Open();

// Draws the logo with its left top corner at x, y (640 x 104 units). steady: the glow keeps still, for work during which
// frames come late (a flash write).
void Draw(float x, float y, bool steady);

}  // namespace omos::logo
