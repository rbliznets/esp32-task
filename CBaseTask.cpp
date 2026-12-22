/*!
	\file
	\brief Base class for implementing FreeRTOS tasks on multi-core CPUs.
	\authors Bliznets R.A. (r.bliznets@gmail.com)
	\version 1.3.0.0
	\date 28.04.2020
	\details This class provides a framework for creating and managing FreeRTOS tasks.
			 It includes message queue handling, task lifecycle management,
			 and support for both standard task functions and ISR-safe functions.
*/
#include "CBaseTask.h"
#include <cstdio>
#include <cstring>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

// Static task function that serves as the entry point for the FreeRTOS task.
// This function is passed to xTaskCreatePinnedToCore and executes the main logic
// defined in the run() method of the CBaseTask instance.
// After run() completes, it cleans up the message queue and parks the task.
// The external owner waits with waitForExit() before deleting the object/task.
void CBaseTask::vTask(void *pvParameters)
{
	CBaseTask *task = (CBaseTask *)pvParameters;
#ifdef CONFIG_ESP_TASK_WDT_INIT
	// Подписка на task watchdog: только задачи с ограниченным временем блокировки
	if (task->mWdtSubscribe)
		esp_task_wdt_add(nullptr);
#endif
	// Cast the parameter back to CBaseTask* and call the instance's run method.
	task->run();
#ifdef CONFIG_ESP_TASK_WDT_INIT
	if (task->mWdtSubscribe)
		esp_task_wdt_delete(nullptr);
#endif

	// Delete the associated message queue after the task logic finishes.
	QueueHandle_t q = __atomic_exchange_n(&task->mTaskQueue, nullptr, __ATOMIC_ACQ_REL);
	if (q != nullptr)
		vQueueDelete(q);
	ESP_LOGD(pcTaskGetName(nullptr), "exit");

	// Последнее обращение к объекту: release/acquire с waitForExit() делает
	// очистку run()/очереди видимой владельцу. Флаг ещё НЕ гарантирует switch-out на SMP.
	task->mRunFinished.store(true, std::memory_order_release);
#if (INCLUDE_vTaskDelete == 1)
	// Не самоудаляемся: handle принадлежит внешнему владельцу до деструктора.
	// waitForExit() ждёт не только suspend, но и ухода с каждого ядра, чтобы
	// удаление извне освободило TCB/стек синхронно, без гонки с idle cleanup.
	vTaskSuspend(nullptr);
#else
	// Без удаления задач остаётся только RTOS-цикл, не использующий объект.
	for (;;)
		vTaskDelay(pdMS_TO_TICKS(1000));
#endif
}

void CBaseTask::waitForExit()
{
	const TaskHandle_t handle = __atomic_load_n(&mTaskHandle, __ATOMIC_ACQUIRE);
	if (handle == nullptr)
		return;
	assert(handle != xTaskGetCurrentTaskHandle());

	while (!mRunFinished.load(std::memory_order_acquire))
		vTaskDelay(1);

#if (INCLUDE_vTaskDelete == 1)
	for (;;)
	{
		// eSuspended alone is insufficient on SMP: the task can already be
		// in the suspended list while its core is still switching it out.
		bool parked = (eTaskGetState(handle) == eSuspended);
		for (BaseType_t core = 0; parked && (core < configNUMBER_OF_CORES); ++core)
			parked = (xTaskGetCurrentTaskHandleForCore(core) != handle);
		if (parked)
			return;
		vTaskDelay(1);
	}
#endif
}

// Destructor for the CBaseTask class.
// Ensures that the associated FreeRTOS task and its message queue are deleted
// if task deletion is supported by FreeRTOS.
CBaseTask::~CBaseTask()
{
#if (INCLUDE_vTaskDelete == 1)
	TaskHandle_t handle = __atomic_exchange_n(&mTaskHandle, nullptr, __ATOMIC_ACQ_REL);
	if (handle != nullptr) // Check if the task handle is valid.
	{
		// При штатном shutdown владелец вызвал waitForExit() ДО delete
		// наследника: задача приостановлена и уже не выполняется ни на одном
		// ядре. Деструктор сохраняет прежнее принудительное удаление для
		// остальных callers; оно не заменяет завершение run().
		// Задачи, созданные через xTaskCreatePinnedToCoreWithCaps()
		// (см. init(), ветка CONFIG_SPIRAM), используют статическое выделение под
		// капотом - обычный vTaskDelete() их TCB/стек вообще не освобождает,
		// нужен именно vTaskDeleteWithCaps() (он сам делает heap_caps_free()/
		// vPortFree() после удаления). Иначе вызывает молчаливую утечку стека
		// на каждое пересоздание задачи.
		// Задача удаляется ДО очереди, чтобы при аварийном удалении работающая
		// задача не обратилась к уже освобождённой mTaskQueue.
#ifdef CONFIG_SPIRAM
		vTaskDeleteWithCaps(handle);
#else
		vTaskDelete(handle);
#endif
	}
#endif
	QueueHandle_t q = __atomic_exchange_n(&mTaskQueue, nullptr, __ATOMIC_ACQ_REL);
	if (q != nullptr)
		vQueueDelete(q);
}

// Initializes the task by creating the message queue and starting the task in the FreeRTOS scheduler.
// Pins the task to the specified CPU core.
void CBaseTask::init(const char *name, unsigned short usStack, UBaseType_t uxPriority, UBaseType_t queueLength, BaseType_t coreID, bool psram)
{
	// Validate input parameters against FreeRTOS configuration limits.
	assert(name != nullptr);
	assert(uxPriority < configMAX_PRIORITIES);
	assert(usStack >= configMINIMAL_STACK_SIZE);
	assert(queueLength > 0);
	assert(std::strlen(name) < configMAX_TASK_NAME_LEN);

	// Prevent re-initializing an already active task.
	if ((__atomic_load_n(&mTaskHandle, __ATOMIC_ACQUIRE) != nullptr) ||
	    (__atomic_load_n(&mTaskQueue, __ATOMIC_ACQUIRE) != nullptr))
	{
		ESP_LOGW(name, "Task already initialized");
		return;
	}

	// Reset before creation: the new task can start on another core immediately.
	mRunFinished.store(false, std::memory_order_relaxed);
	mDroppedMessages.store(0, std::memory_order_relaxed);
	// Create the FreeRTOS queue for task messages.
	QueueHandle_t q = xQueueCreate(queueLength, sizeof(STaskMessage));
	if (q == nullptr)
	{
		ESP_LOGE(name, "Task queue creation failed");
		return;
	}
	__atomic_store_n(&mTaskQueue, q, __ATOMIC_RELEASE);
	BaseType_t created;
	TaskHandle_t handle = nullptr;

#ifdef CONFIG_SPIRAM
	if (psram)
	{
		// Create the FreeRTOS task pinned to the specified core, using PSRAM for the stack.
		created = xTaskCreatePinnedToCoreWithCaps(vTask, name, usStack, this, uxPriority, &handle, coreID, MALLOC_CAP_SPIRAM);
	}
	else
	{
		// Create the FreeRTOS task pinned to the specified core, using standard heap for the stack.
		created = xTaskCreatePinnedToCoreWithCaps(vTask, name, usStack, this, uxPriority, &handle, coreID, MALLOC_CAP_INTERNAL);
	}
#else
	// Create the FreeRTOS task, pin it to the specified core, and store its handle.
	created = xTaskCreatePinnedToCore(vTask, name, usStack, this, uxPriority, &handle, coreID);
#endif
	if (created != pdPASS)
	{
		ESP_LOGE(name, "Task creation failed");
		__atomic_store_n(&mTaskHandle, nullptr, __ATOMIC_RELEASE);
		QueueHandle_t oldQ = __atomic_exchange_n(&mTaskQueue, nullptr, __ATOMIC_ACQ_REL);
		if (oldQ != nullptr)
			vQueueDelete(oldQ);
	}
	else
	{
		__atomic_store_n(&mTaskHandle, handle, __ATOMIC_RELEASE);
	}
}

// Sends a message to the end of the task's queue.
// Optionally sends a task notification and frees memory on failure.
// Returns true if the message was successfully sent, false otherwise.
bool CBaseTask::sendMessage(STaskMessage *msg, TickType_t xTicksToWait, bool free_mem)
{
	assert(msg != nullptr); // Ensure the message pointer is valid.
	if (msg == nullptr)
		return false;

	QueueHandle_t q = __atomic_load_n(&mTaskQueue, __ATOMIC_ACQUIRE);
	if (q == nullptr)
	{
		if (free_mem)
			vPortFree(msg->msgBody);
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

	// Attempt to send the message to the back of the queue.
	if (xQueueSend(q, msg, xTicksToWait) == pdPASS)
	{
		// If notification is enabled, notify the task.
		if (mNotify != 0)
		{
			TaskHandle_t handle = __atomic_load_n(&mTaskHandle, __ATOMIC_ACQUIRE);
			if (handle == nullptr)
			{
				mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			return (xTaskNotify(handle, mNotify, eSetBits) == pdPASS);
		}
		else
			return true; // Message sent successfully without notification.
	}
	else
	{
		// If sending failed, free the message body memory if requested.
		// Never call traceLog here: CTraceTask inherits CBaseTask, so logging on queue full
		// would self-deadlock CTraceList::mMutex.
		if (free_mem)
			vPortFree(msg->msgBody);
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
}

// Sends a message to the front of the task's queue (highest priority).
// Optionally sends a task notification and frees memory on failure.
// Returns true if the message was successfully sent, false otherwise.
bool CBaseTask::sendMessageFront(STaskMessage *msg, TickType_t xTicksToWait, bool free_mem)
{
	assert(msg != nullptr); // Ensure the message pointer is valid.
	if (msg == nullptr)
		return false;

	QueueHandle_t q = __atomic_load_n(&mTaskQueue, __ATOMIC_ACQUIRE);
	if (q == nullptr)
	{
		if (free_mem)
			vPortFree(msg->msgBody);
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

	// Attempt to send the message to the front of the queue.
	if (xQueueSendToFront(q, msg, xTicksToWait) == pdPASS)
	{
		// If notification is enabled, notify the task.
		if (mNotify != 0)
		{
			TaskHandle_t handle = __atomic_load_n(&mTaskHandle, __ATOMIC_ACQUIRE);
			if (handle == nullptr)
			{
				mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			return (xTaskNotify(handle, mNotify, eSetBits) == pdPASS);
		}
		else
			return true; // Message sent successfully without notification.
	}
	else
	{
		// If sending failed, free the message body memory if requested.
		// Never call traceLog here (avoids self-deadlock via CTraceTask).
		if (free_mem)
			vPortFree(msg->msgBody);
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
}

// Sends a message to the task's queue from an Interrupt Service Routine (ISR).
// This function is marked with IRAM_ATTR for faster execution from ISR context.
// Optionally sends a task notification from ISR context.
// Returns true if the message was successfully sent, false otherwise.
bool IRAM_ATTR CBaseTask::sendMessageFromISR(STaskMessage *msg, BaseType_t *pxHigherPriorityTaskWoken)
{
	if (msg == nullptr)
		return false;

	QueueHandle_t q = __atomic_load_n(&mTaskQueue, __ATOMIC_ACQUIRE);
	if (q == nullptr)
	{
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

	// Attempt to send the message to the back of the queue from ISR context.
	if (xQueueSendToBackFromISR(q, msg, pxHigherPriorityTaskWoken) == pdPASS)
	{
		// If notification is enabled, notify the task from ISR context.
		if (mNotify != 0)
		{
			TaskHandle_t handle = __atomic_load_n(&mTaskHandle, __ATOMIC_ACQUIRE);
			if ((handle != nullptr) && (xTaskNotifyFromISR(handle, mNotify, eSetBits, pxHigherPriorityTaskWoken) == pdPASS))
			{
				return true;
			}
			else
			{
				// Never call TRACE_FROM_ISR here: infinite recursion if CTraceTask's queue is full.
				mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
		}
		else
			return true; // Message sent successfully without notification.
	}
	else
	{
		// Never call TRACE_FROM_ISR here: infinite recursion if CTraceTask's queue is full.
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
}

// Sends a message to the front of the task's queue from an Interrupt Service Routine (ISR).
// This function is marked with IRAM_ATTR for faster execution from ISR context.
// Optionally sends a task notification from ISR context.
// Returns true if the message was successfully sent, false otherwise.
bool IRAM_ATTR CBaseTask::sendMessageFrontFromISR(STaskMessage *msg, BaseType_t *pxHigherPriorityTaskWoken)
{
	if (msg == nullptr)
		return false;

	QueueHandle_t q = __atomic_load_n(&mTaskQueue, __ATOMIC_ACQUIRE);
	if (q == nullptr)
	{
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

	// Attempt to send the message to the front of the queue from ISR context.
	if (xQueueSendToFrontFromISR(q, msg, pxHigherPriorityTaskWoken) == pdPASS)
	{
		// If notification is enabled, notify the task from ISR context.
		if (mNotify != 0)
		{
			TaskHandle_t handle = __atomic_load_n(&mTaskHandle, __ATOMIC_ACQUIRE);
			if ((handle != nullptr) && (xTaskNotifyFromISR(handle, mNotify, eSetBits, pxHigherPriorityTaskWoken) == pdPASS))
			{
				return true;
			}
			else
			{
				// Never call TRACE_FROM_ISR here: infinite recursion if CTraceTask's queue is full.
				mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
		}
		else
			return true; // Message sent successfully without notification.
	}
	else
	{
		// Never call TRACE_FROM_ISR here: infinite recursion if CTraceTask's queue is full.
		mDroppedMessages.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
}

// Receives a message from the task's queue.
// Blocks for up to xTicksToWait ticks if the queue is empty.
// Returns true if a message was successfully received, false if the timeout expired.
bool CBaseTask::getMessage(STaskMessage *msg, TickType_t xTicksToWait)
{
	assert(msg != nullptr); // Ensure the message pointer is valid for receiving data.
	if (msg == nullptr)
		return false;

	QueueHandle_t q = __atomic_load_n(&mTaskQueue, __ATOMIC_ACQUIRE);
	if (q == nullptr)
		return false;

	// Attempt to receive a message from the queue.
	const bool res = (xQueueReceive(q, msg, xTicksToWait) == pdTRUE);
	// Каждая итерация цикла задачи начинается с этого вызова: сбрасываем watchdog
	wdtReset();
	return res;
}

// Allocates memory for the message body and initializes the message header.
// Uses PSRAM if available and requested, otherwise uses standard heap.
// Returns a pointer to the allocated memory block for the message body.
uint8_t *CBaseTask::allocNewMsg(STaskMessage *msg, uint16_t cmd, uint16_t size, bool psram)
{
	assert(msg != nullptr); // Ensure the message pointer is valid.
	assert(size > 0);		// Size must be greater than zero.

	// Initialize the message header fields.
	msg->msgID = cmd;
	msg->shortParam = size;

#ifdef CONFIG_SPIRAM
	// heap_caps_malloc_prefer перебирает наборы флагов по порядку, поэтому предпочтение
	// (PSRAM для больших тел сообщений, внутренняя память для остальных) сохраняется, но
	// исчерпание одного пула больше не оставляет вызывающего с nullptr, пока есть второй.
	// Тела сообщений читаются только из задач, так что PSRAM для них безопасна - в отличие
	// от буферов под DMA и данных, к которым обращаются IRAM-обработчики прерываний.
	if (psram)
		msg->msgBody = heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	else
		msg->msgBody = heap_caps_malloc_prefer(size, 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, MALLOC_CAP_SPIRAM);
#else
	// If PSRAM is not configured, allocate from the standard FreeRTOS heap.
	msg->msgBody = pvPortMalloc(msg->shortParam);
#endif // CONFIG_SPIRAM

	// Return a pointer to the allocated message body memory.
	return (uint8_t *)msg->msgBody;
}
