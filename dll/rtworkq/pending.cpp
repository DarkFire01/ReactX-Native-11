/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exports that are not written yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/* Only windows.h, so the placeholders do not clash with the SDK prototypes */
#include <windows.h>

#define RQ_PLACEHOLDER(Name) \
    EXTERN_C \
    HRESULT \
    WINAPI \
    Name(VOID) \
    { \
        return E_NOTIMPL; \
    }

RQ_PLACEHOLDER(RtwqAddPeriodicCallback)
RQ_PLACEHOLDER(RtwqAllocateSerialWorkQueue)
RQ_PLACEHOLDER(RtwqAllocateWorkQueue)
RQ_PLACEHOLDER(RtwqBeginRegisterWorkQueueWithMMCSS)
RQ_PLACEHOLDER(RtwqBeginUnregisterWorkQueueWithMMCSS)
RQ_PLACEHOLDER(RtwqCancelDeadline)
RQ_PLACEHOLDER(RtwqCancelWorkItem)
RQ_PLACEHOLDER(RtwqCreateAsyncResult)
RQ_PLACEHOLDER(RtwqDebugGetOutstandingRefs)
RQ_PLACEHOLDER(RtwqDebugSetCleanShutdown)
RQ_PLACEHOLDER(RtwqEndRegisterWorkQueueWithMMCSS)
RQ_PLACEHOLDER(RtwqEndUnregisterWorkQueueWithMMCSS)
RQ_PLACEHOLDER(RtwqGetPlatform)
RQ_PLACEHOLDER(RtwqGetWorkQueueMMCSSClass)
RQ_PLACEHOLDER(RtwqGetWorkQueueMMCSSPriority)
RQ_PLACEHOLDER(RtwqGetWorkQueueMMCSSTaskId)
RQ_PLACEHOLDER(RtwqInvokeCallback)
RQ_PLACEHOLDER(RtwqJoinWorkQueue)
RQ_PLACEHOLDER(RtwqLockPlatform)
RQ_PLACEHOLDER(RtwqLockSharedWorkQueue)
RQ_PLACEHOLDER(RtwqLockWorkQueue)
RQ_PLACEHOLDER(RtwqPutWaitingWorkItem)
RQ_PLACEHOLDER(RtwqPutWorkItem)
RQ_PLACEHOLDER(RtwqRegisterPlatformEvents)
RQ_PLACEHOLDER(RtwqRegisterPlatformWithMMCSS)
RQ_PLACEHOLDER(RtwqRemovePeriodicCallback)
RQ_PLACEHOLDER(RtwqScheduleWorkItem)
RQ_PLACEHOLDER(RtwqSetDeadline)
RQ_PLACEHOLDER(RtwqSetDeadline2)
RQ_PLACEHOLDER(RtwqSetLongRunning)
RQ_PLACEHOLDER(RtwqShutdown)
RQ_PLACEHOLDER(RtwqStartup)
RQ_PLACEHOLDER(RtwqUnjoinWorkQueue)
RQ_PLACEHOLDER(RtwqUnlockPlatform)
RQ_PLACEHOLDER(RtwqUnlockWorkQueue)
RQ_PLACEHOLDER(RtwqUnregisterPlatformEvents)
RQ_PLACEHOLDER(RtwqUnregisterPlatformFromMMCSS)
