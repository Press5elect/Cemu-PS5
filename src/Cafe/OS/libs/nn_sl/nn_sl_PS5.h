#pragma once
// Cemu-PS5: the part of nn_sl in nn_sl_PS5.cpp, called by nn_sl.cpp's module.
// Copyright (C) 2026 Press5elect

namespace nn::sl
{
	void PS5_Map();
	void PS5_Load(); // makes the library's own objects
	void PS5_Unmap();
	MPTR GetDefaultWhiteListAccessorPS5(); // in nn_sl.cpp
}
