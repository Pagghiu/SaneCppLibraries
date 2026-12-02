// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/CompilerMacrosExport.h"

#ifndef SC_EXPORT_LIBRARY_TLS
#define SC_EXPORT_LIBRARY_TLS 0
#endif
#define SC_TLS_EXPORT SC_COMPILER_LIBRARY_EXPORT(SC_EXPORT_LIBRARY_TLS)
