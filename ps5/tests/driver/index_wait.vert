#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
layout(location=0) out vec4 c;
void main(){ c=vec4(gl_VertexIndex); gl_Position=vec4(gl_VertexIndex&1,gl_VertexIndex>>1,0,1);}
