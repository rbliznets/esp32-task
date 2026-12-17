/*!
  \file
  \brief Модульные тесты для task.
  \authors Близнец Р.А. (r.bliznets@gmail.com)
  \version 0.0.0.1
  \date 05.05.2022
  \copyright (c) Copyright 2022, ООО "Глобал Ориент", Москва, Россия, http://www.glorient.ru/
*/

#include <limits.h>
#include <cstring>
#include "unity.h"
#include "CSoftwareTimer.h"
#include "CDelayTimer.h"
#include "CTrace.h"
#include "baseTaskTest.h"
#include "unity_test_utils_memory.h"
#include "esp_heap_caps.h"

#define countof(x) (sizeof(x) / sizeof(x[0]))

namespace
{
class CShutdownTestTask : public CBaseTask
{
  bool mCleanupDone = false;

  void run() override
  {
    STaskMessage msg;
    while (!getMessage(&msg, portMAX_DELAY) || (msg.msgID != MSG_END_TASK))
    {
    }
    // The owner must wait for cleanup, not merely delivery of END or a task state.
    vTaskDelay(3);
    mCleanupDone = true;
  }

public:
  bool cleanupDone() const { return mCleanupDone; }
};
}

TEST_CASE("CBaseTask waitForExit before init", "[task][lifecycle]")
{
  CShutdownTestTask task;
  task.waitForExit();
  TEST_ASSERT_NULL(task.getTask());
}

#if (INCLUDE_vTaskDelete == 1)
namespace
{
class CJoinTestTask : public CBaseTask
{
  CBaseTask *mTarget;

  void run() override
  {
    entered.store(true, std::memory_order_release);
    mTarget->waitForExit();
    joined.store(true, std::memory_order_release);
  }

public:
  std::atomic<bool> entered{false};
  std::atomic<bool> joined{false};
  explicit CJoinTestTask(CBaseTask *target) : mTarget(target) {}
};
}

TEST_CASE("CBaseTask waitForExit rejects suspension during run", "[task][lifecycle]")
{
  CShutdownTestTask *target = new CShutdownTestTask();
  target->init("join_target", 4096, 3, 1, 0);
  TEST_ASSERT_NOT_NULL(target->getTask());
  vTaskSuspend(target->getTask()); // not the terminal suspension: run() has not returned

  CJoinTestTask *waiter = new CJoinTestTask(target);
  waiter->init("join_waiter", 4096, 3, 1, configNUMBER_OF_CORES - 1);
  TEST_ASSERT_NOT_NULL(waiter->getTask());
  const TickType_t start = xTaskGetTickCount();
  while (!waiter->entered.load(std::memory_order_acquire) &&
         ((xTaskGetTickCount() - start) < pdMS_TO_TICKS(1000)))
    vTaskDelay(1);
  TEST_ASSERT_TRUE(waiter->entered.load(std::memory_order_acquire));
  vTaskDelay(3);
  TEST_ASSERT_FALSE(waiter->joined.load(std::memory_order_acquire));

  vTaskResume(target->getTask());
  TEST_ASSERT_TRUE(target->sendCmd(MSG_END_TASK, 0, 0, portMAX_DELAY));
  waiter->waitForExit();
  TEST_ASSERT_TRUE(waiter->joined.load(std::memory_order_acquire));
  TEST_ASSERT_TRUE(target->cleanupDone());
  delete waiter;
  delete target;
}

TEST_CASE("CBaseTask graceful shutdown joins all cores", "[task][lifecycle]")
{
  // No extra delay after waitForExit(): deletion must already be synchronous,
  // including internal WithCaps allocations when CONFIG_SPIRAM is enabled.
  unity_utils_record_free_mem();
  for (BaseType_t core = 0; core < configNUMBER_OF_CORES; ++core)
  {
    for (int iteration = 0; iteration < 8; ++iteration)
    {
      CShutdownTestTask *task = new CShutdownTestTask();
      task->init("shutdown", 4096, 3, 1, core);
      TEST_ASSERT_NOT_NULL(task->getTask());
      TEST_ASSERT_TRUE(task->sendCmd(MSG_END_TASK, 0, 0, portMAX_DELAY));
      task->waitForExit();
      TEST_ASSERT_TRUE(task->cleanupDone()); // synchronized by waitForExit's acquire
      TEST_ASSERT_FALSE(task->isRun());
      TEST_ASSERT_NOT_NULL(task->getTask()); // destructor, not run(), owns the handle
      TEST_ASSERT_EQUAL_INT(eSuspended, eTaskGetState(task->getTask()));
      for (BaseType_t currentCore = 0; currentCore < configNUMBER_OF_CORES; ++currentCore)
        TEST_ASSERT_TRUE(xTaskGetCurrentTaskHandleForCore(currentCore) != task->getTask());
      delete task;
    }
  }
  unity_utils_evaluate_leaks_direct(0);
}

#ifdef CONFIG_SPIRAM
TEST_CASE("CBaseTask graceful shutdown frees PSRAM stack", "[task][lifecycle]")
{
  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0)
    TEST_IGNORE_MESSAGE("PSRAM is not available on this target");
  unity_utils_record_free_mem();
  for (BaseType_t core = 0; core < configNUMBER_OF_CORES; ++core)
  {
    CShutdownTestTask *task = new CShutdownTestTask();
    task->init("shutdown_psram", 4096, 3, 1, core, true);
    TEST_ASSERT_NOT_NULL(task->getTask());
    TEST_ASSERT_TRUE(task->sendCmd(MSG_END_TASK, 0, 0, portMAX_DELAY));
    task->waitForExit();
    TEST_ASSERT_TRUE(task->cleanupDone());
    delete task;
  }
  unity_utils_evaluate_leaks_direct(0);
}
#endif
#endif

/// Тест таймера FreeRTOS.
TEST_CASE("CSoftwareTimer", "[task]")
{
  unity_utils_record_free_mem();

  CSoftwareTimer *tm = nullptr;
  tm = new CSoftwareTimer(1);
  TEST_ASSERT_TRUE(tm != nullptr);

  STARTTIMESHOT();
  TEST_ASSERT_EQUAL_INT(0, tm->start(100));
  uint32_t flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  STOPTIMESHOT("100mSec time");

  STARTTIMESHOT();
  TEST_ASSERT_EQUAL_INT(0, tm->start(100, true));
  flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  STOPTIMESHOT("300mSec time");

  TEST_ASSERT_EQUAL_INT(0, tm->stop());
  delete tm;
  vTaskDelay(pdMS_TO_TICKS(10));

  unity_utils_evaluate_leaks_direct(0);
#ifdef CONFIG_HEAP_POISONING_COMPREHENSIVE
  heap_caps_check_integrity_all(true);
#endif
}

TEST_CASE("CDelayTimer", "[task]")
{
  unity_utils_record_free_mem();

  CDelayTimer *tm = new CDelayTimer();

  uint32_t flag = 0;
  STARTTIMESHOT();
  TEST_ASSERT_EQUAL_INT(0, tm->start(1, 250));
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(10)));
  STOPTIMESHOT("250usec time");

  STARTTIMESHOT();
  TEST_ASSERT_EQUAL_INT(0, tm->start(1, 100 * 1000, true));
  flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  flag = 0;
  TEST_ASSERT_TRUE(xTaskNotifyWait(0, (1 << 1), &flag, pdMS_TO_TICKS(500)));
  STOPTIMESHOT("300mSec time");

  TEST_ASSERT_EQUAL_INT(0, tm->stop());

  STARTTIMESHOT();
  TEST_ASSERT_EQUAL_INT(0, tm->wait(750));
  STOPTIMESHOT("750usec time");

  vTaskDelay(pdMS_TO_TICKS(10));

  delete tm;

  unity_utils_evaluate_leaks_direct(136);
#ifdef CONFIG_HEAP_POISONING_COMPREHENSIVE
  heap_caps_check_integrity_all(true);
#endif
}

void CBaseTaskTest::run()
{
  mNotify = BIT(BASETASKTEST_QUEUE_BIT);

  uint32_t flags;
  STaskMessage msg;
#ifdef CONFIG_DEBUG_CODE
  TRACE("Task start", mNotify, false);
#endif

  for (;;)
  {
    if (xTaskNotifyWait(0, 0xffffffff, &flags, portMAX_DELAY) == pdTRUE)
    {
      if ((flags & BASETASKTEST_QUEUE_FLAG) != 0)
      {
        while (getMessage(&msg))
        {
          switch (msg.msgID)
          {
          case MSG_ECHO:
            vPortFree(msg.msgBody);
            mFlag = true;
            break;
          default:
            // TRACE("Terminate",0,false);
            return;
          }
        }
      }
    }
  }
}

/// Тест CBaseTask.
TEST_CASE("CBaseTask", "[task]")
{
  uint32_t mem1 = esp_get_free_heap_size();

  CBaseTaskTest *tsk = new CBaseTaskTest();
  tsk->init("base", 4096, 3, 10, 0);
  vTaskDelay(pdMS_TO_TICKS(100));
  TEST_ASSERT_TRUE(tsk->isRun());
  delete tsk;
  vTaskDelay(pdMS_TO_TICKS(10));

  STaskMessage msg;
  tsk = new CBaseTaskTest();
  tsk->init("base", 4096, 3, 10, 1);
  TEST_ASSERT_NOT_NULL(tsk->allocNewMsg(&msg, MSG_ECHO, 512));
  TEST_ASSERT_TRUE(tsk->sendMessage(&msg, 10, true));
  vTaskDelay(pdMS_TO_TICKS(10));
  TEST_ASSERT_TRUE(tsk->mFlag);
  msg.msgID = MSG_TERMINATE;
  TEST_ASSERT_TRUE(tsk->sendMessage(&msg, 10));
  tsk->waitForExit();
  delete tsk;
  vTaskDelay(pdMS_TO_TICKS(10));

  uint32_t mem2 = esp_get_free_heap_size();
  if (mem1 != mem2)
  {
    TRACE("memory leak", mem1 - mem2, false);
    TRACE("start", mem1, false);
    TRACE("stop", mem2, false);
    TEST_FAIL_MESSAGE("memory leak");
  }
}
