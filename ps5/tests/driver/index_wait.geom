#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// A rectangle of the three vertices given, as rectsEmulationGS_source makes it.
layout(triangles) in; layout(triangle_strip,max_vertices=4) out;
layout(location=0) in vec4 c[]; layout(location=0) out vec4 o;
void main(){
 for(int i=0;i<3;i++){o=c[i];gl_Position=gl_in[i].gl_Position;EmitVertex();}
 o=c[2]+c[1]-c[0];gl_Position=gl_in[2].gl_Position+gl_in[1].gl_Position-gl_in[0].gl_Position;EmitVertex();}
