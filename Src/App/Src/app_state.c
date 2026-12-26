#include "app_state.h"

#include <stddef.h>
#include <string.h>

#include "app_config.h"

bool App_State_Init(App_State *state)
{
    if (state == NULL)
    {
        return false;
    }

    memset(state, 0, sizeof(*state));
    /*
     * F8：上电默认开启记录；P6 的 PB1 启停按键只修改这个字段，
     * 暂停期间仍持续采集并输出 CSV，只是不写 Flash。
     */
    state->snapshot.recording = true;
    state->mutex = xSemaphoreCreateMutex();
    return (state->mutex != NULL);
}

bool App_State_IsReady(const App_State *state)
{
    return (state != NULL) && (state->mutex != NULL);
}

App_Snapshot *App_State_Lock(App_State *state, uint32_t timeout_ms)
{
    if ((state == NULL) || (state->mutex == NULL))
    {
        return NULL;
    }
    if (xSemaphoreTake(state->mutex, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
    {
        return NULL;
    }

    return &state->snapshot;
}

void App_State_Unlock(App_State *state)
{
    if ((state != NULL) && (state->mutex != NULL))
    {
        (void)xSemaphoreGive(state->mutex);
    }
}

bool App_State_GetSnapshot(App_State *state, App_Snapshot *snapshot,
                           uint32_t timeout_ms)
{
    App_Snapshot *current;

    if (snapshot == NULL)
    {
        return false;
    }

    current = App_State_Lock(state, timeout_ms);
    if (current == NULL)
    {
        return false;
    }

    *snapshot = *current;
    App_State_Unlock(state);
    return true;
}

bool App_State_Heartbeat(App_State *state, App_TaskId task)
{
    App_Snapshot *snapshot;

    if (((uint32_t)task) >= ((uint32_t)APP_TASK_ID_COUNT))
    {
        return false;
    }

    snapshot = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
    if (snapshot == NULL)
    {
        return false;
    }

    snapshot->heartbeats[task]++;
    App_State_Unlock(state);
    return true;
}
