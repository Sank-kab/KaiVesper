/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include "console_titles.h"

/* Writes a diagnostic snapshot of installed console Hosts' NACP profiles and
 * recent Switch 2 erpt:r reports (100% read-only) to sdmc:/vesper/host_npdm_audit.txt.
 * Invoked only when Service Stand-in Debug Log (ON + Log) is enabled. */
void vesper_write_host_audit(const VesperConsoleCatalog* cc);
