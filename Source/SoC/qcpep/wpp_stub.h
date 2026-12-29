/* WPP stub: lets QualcommPEP build with clang without tracewpp.exe. Traces compile to nothing. */
#pragma once
#define WPP_INIT_TRACING(a, b) ((void)0)
#define WPP_CLEANUP(a)         ((void)0)
#define WPP_CHECK_INIT
#define WPP_LEVEL_ENABLED(flags) 0
#define WPP_CONTROL(x)           (*(const struct { unsigned char Level; } *)&g_wpp_stub_ctl)
static const unsigned char g_wpp_stub_ctl = 0;
#define WPP_LEVEL_LOGGER(flags) 0
/* UMI_PLOG: traces go to the ramoops console zone at PA 0xB0000000 (see plog.c). */
#ifdef UMI_PLOG
void umi_plog(int level, const char *fmt, ...);
#define TraceEvents(level, flags, ...) umi_plog((level), __VA_ARGS__)
#else
#define TraceEvents(level, flags, ...) ((void)0)
#endif
#ifndef TRACE_LEVEL_VERBOSE
#define TRACE_LEVEL_NONE        0
#define TRACE_LEVEL_CRITICAL    1
#define TRACE_LEVEL_FATAL       1
#define TRACE_LEVEL_ERROR       2
#define TRACE_LEVEL_WARNING     3
#define TRACE_LEVEL_INFORMATION 4
#define TRACE_LEVEL_VERBOSE     5
#endif
