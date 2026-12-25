// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
void outputShader()
{
	colorOut0 = vec4(texture(textureSrc, passUV).bgr, 1.0); // red and blue change places: seen in the picture
}
