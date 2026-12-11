/*************************************************************************
    > File Name: upnp_log.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 15时17分00秒
 ************************************************************************/

#ifndef __UPNP_LOGGER_H__
#define __UPNP_LOGGER_H__

#if defined(UPNP_ENABLE_LOG)
#include <log2/log.h>
#else

#ifndef LOGD
#define LOGD(...) (void)0
#endif

#ifndef LOGI
#define LOGI(...) (void)0
#endif

#ifndef LOGW
#define LOGW(...) (void)0
#endif

#ifndef LOGE
#define LOGE(...) (void)0
#endif

#ifndef LOGF
#define LOGF(...) (void)0
#endif

#ifndef LOG_ASSERT
#define LOG_ASSERT(cond, ...) (void)0
#endif

#ifndef LOG_ASSERT2
#define LOG_ASSERT2(cond) (void)0
#endif

#endif // UPNP_ENABLE_LOG

#endif // __UPNP_LOGGER_H__