// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/CompilerMacrosExport.h"

#ifndef SC_EXPORT_LIBRARY_HTTPS
#define SC_EXPORT_LIBRARY_HTTPS 0
#endif
#define SC_HTTPS_EXPORT SC_COMPILER_LIBRARY_EXPORT(SC_EXPORT_LIBRARY_HTTPS)
