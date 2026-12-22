/*!
	\file
	\brief Hardware timer for FreeRTOS tasks.
	\authors Bliznets R.A. (r.bliznets@gmail.com)
	\version 1.3.0.0
	\date 31.03.2023
	\details The CDelayTimer class implements management of a hardware timer for use in FreeRTOS tasks.
			 It supports task notifications and sending messages when a specified time interval elapses.
*/

#include "CDelayTimer.h" // Header file for the CDelayTimer class
#include <cstdio>		 // Standard library for input/output operations
#include "CTrace.h"		 // Library for tracing and logging

/**
 * \brief Constructor for the CDelayTimer class.
 * \param xNotifyBit Notification bit (0-31) used for notifying the task.
 * \param timerCmd Timer command passed in the message.
 * \details Initializes the timer with default settings: frequency 1 MHz, counting up.
 *          Registers a callback function to handle timer events.
 */
CDelayTimer::CDelayTimer(uint8_t xNotifyBit, uint16_t timerCmd) : mNotifyBit(xNotifyBit), mTimerCmd(timerCmd)
{
	assert(xNotifyBit < 32); // Verify the notification bit is valid (0-31)

	// Configure the timer settings
	gptimer_config_t mTimer_config = {
		.clk_src = GPTIMER_CLK_SRC_DEFAULT, // Default clock source
		.direction = GPTIMER_COUNT_UP,		// Count up
		.resolution_hz = 1000000,			// Frequency 1 MHz (1 tick = 1 microsecond)
		.intr_priority = 0,					// Interrupt priority
		.flags = {
			.intr_shared = 1,
			.allow_pd = 0,
		}
	};

	// Register the callback function for handling timer events
	gptimer_event_callbacks_t cbs = {
		.on_alarm = timer_on_alarm_cb // Pointer to the callback function
	};

	esp_err_t er;
	// Create a new timer
	if ((er = gptimer_new_timer(&mTimer_config, &mTimerHandle)) != ESP_OK)
	{
		mTimerHandle = nullptr;
		TRACE_ERROR("CDelayTimer:gptimer_new_timer failed", er); // Log error
	}
	else
	{
		// Register the callback function
		if ((er = gptimer_register_event_callbacks(mTimerHandle, &cbs, this)) != ESP_OK)
		{
			TRACE_ERROR("CDelayTimer:gptimer_register_event_callbacks failed", er); // Log error
			gptimer_del_timer(mTimerHandle);										// Delete timer on error
			mTimerHandle = nullptr;
		}
	}
}

/**
 * \brief Destructor for the CDelayTimer class.
 * \details Stops the timer and deletes it.
 */
CDelayTimer::~CDelayTimer()
{
	stop();											// Stop the timer
	if (mTimerHandle != nullptr)
	{
		esp_err_t er = gptimer_del_timer(mTimerHandle); // Delete the timer
		mTimerHandle = nullptr;
		if (er != ESP_OK)
		{
			TRACE_ERROR("CDelayTimer:gptimer_del_timer failed", er); // Log error
		}
	}
}

/**
 * \brief Callback function called when the timer triggers an alarm.
 * \param timer Timer handle.
 * \param edata Timer event data.
 * \param user_ctx Pointer to the CDelayTimer object.
 * \return Always returns true.
 * \details Calls the timer() method of the CDelayTimer object.
 */
bool IRAM_ATTR CDelayTimer::timer_on_alarm_cb(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *user_ctx)
{
	CDelayTimer *tm = (CDelayTimer *)user_ctx; // Cast the pointer
	return tm->timer();						   // Return true only if a higher-priority task was woken
}

/**
 * \brief Starts the timer to notify a task.
 * \param xNotifyBit Notification bit (0-31).
 * \param period Timer period in microseconds.
 * \param autoRefresh Flag for automatic timer restart.
 * \return 0 on success, otherwise an error code.
 * \details Configures the timer to notify the current task when the period expires.
 */
int CDelayTimer::start(uint8_t xNotifyBit, uint32_t period, bool autoRefresh)
{
	assert(xNotifyBit < 32);		   // Verify the notification bit is valid (0-31)
	assert(period > 0);				   // Verify the period in microseconds is valid
	if ((mTimerHandle == nullptr) || (xNotifyBit >= 32) || (period == 0))
		return -1;

	esp_err_t er;
	stop(); // Stop the timer before configuring

	mTaskToNotify = xTaskGetCurrentTaskHandle();			 // Get the handle of the current task
	mNotifyBit = xNotifyBit;								 // Set the notification bit
	mEventType = ETimerEvent::Notify;						 // Set the event type
	m_alarm_config.alarm_count = period;					 // Set the timer period
	m_alarm_config.flags.auto_reload_on_alarm = autoRefresh; // Configure auto-reload

	// Configure the timer action on alarm
	if ((er = gptimer_set_alarm_action(mTimerHandle, &m_alarm_config)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_set_alarm_action failed!", er); // Log error
		return -3;
	}

	// Enable the timer
	if ((er = gptimer_enable(mTimerHandle)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_enable failed", er); // Log error
		return -4;
	}

	// Reset the timer counter
	if ((er = gptimer_set_raw_count(mTimerHandle, 0)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_set_raw_count failed", er); // Log error
		gptimer_disable(mTimerHandle);								 // Disable timer on error
		return -5;
	}

	// Start the timer
	if ((er = gptimer_start(mTimerHandle)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_start failed!", er); // Log error
		gptimer_disable(mTimerHandle);						  // Disable timer on error
		return -6;
	}

	mRun = true; // Set the timer running flag
	return 0;
}

/**
 * \brief Starts the timer to send a message to a task.
 * \param task Pointer to the task to which the message will be sent.
 * \param event Type of event (sending message to front or back of queue).
 * \param period Timer period in microseconds.
 * \param autoRefresh Flag for automatic timer restart.
 * \return 0 on success, otherwise an error code.
 * \details Configures the timer to send a message to the task when the period expires.
 */
int CDelayTimer::start(CBaseTask *task, ETimerEvent event, uint32_t period, bool autoRefresh)
{
	assert(task != nullptr);		   // Verify the task pointer is valid
	assert(period > 0);				   // Verify the period in microseconds is valid
	if ((mTimerHandle == nullptr) || (task == nullptr) || (period == 0))
		return -1;

	esp_err_t er;
	stop(); // Stop the timer before configuring

	mEventType = event;				  // Set the event type
	mTask = task;					  // Set the target task
	mTaskToNotify = mTask->getTask(); // Get the task handle

	m_alarm_config.alarm_count = period;					 // Set the timer period
	m_alarm_config.flags.auto_reload_on_alarm = autoRefresh; // Configure auto-reload

	// Configure the timer action on alarm
	if ((er = gptimer_set_alarm_action(mTimerHandle, &m_alarm_config)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_set_alarm_action failed!", er); // Log error
		return -3;
	}

	// Enable the timer
	if ((er = gptimer_enable(mTimerHandle)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_enable failed", er); // Log error
		return -4;
	}

	// Reset the timer counter
	if ((er = gptimer_set_raw_count(mTimerHandle, 0)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_set_raw_count failed", er); // Log error
		gptimer_disable(mTimerHandle);								 // Disable timer on error
		return -5;
	}

	// Start the timer
	if ((er = gptimer_start(mTimerHandle)) != ESP_OK)
	{
		TRACE_ERROR("CDelayTimer:gptimer_start failed!", er); // Log error
		gptimer_disable(mTimerHandle);						  // Disable timer on error
		return -6;
	}

	mRun = true; // Set the timer running flag
	return 0;
}

/**
 * \brief Stops the timer.
 * \return 0 on success, otherwise -1.
 * \details Stops and disables the timer.
 */
int CDelayTimer::stop()
{
	if (mRun && (mTimerHandle != nullptr))
	{
		gptimer_stop(mTimerHandle);	   // Stop the timer
		gptimer_disable(mTimerHandle); // Disable the timer
		mRun = false;				   // Clear the timer running flag
		return 0;
	}
	else
	{
		mRun = false;
		return -1; // Timer is already stopped
	}
}

/**
 * \brief Waits for the timer to trigger.
 * \param period Wait period in microseconds.
 * \param xNotifyBit Notification bit (0-31).
 * \return 0 on success, otherwise an error code.
 * \details Starts the timer and waits for its notification.
 */
int CDelayTimer::wait(uint32_t period, uint8_t xNotifyBit)
{
	if ((mTimerHandle == nullptr) || (xNotifyBit >= 32) || (period == 0))
		return -1;

	const uint32_t mask = (1UL << xNotifyBit);
	uint32_t stale = 0;
	xTaskNotifyWait(0, mask, &stale, 0);

	if (start(xNotifyBit, period, false) != 0) // Start the timer
		return -1;

	const uint64_t timeoutMs = ((uint64_t)period / 1000ULL) + 10ULL;
	const uint64_t rawTicks = ((timeoutMs * (uint64_t)configTICK_RATE_HZ) + 999ULL) / 1000ULL;
	const TickType_t timeoutTicks = (rawTicks >= (uint64_t)portMAX_DELAY) ? (portMAX_DELAY - 1) : (TickType_t)rawTicks;
	const TickType_t startTick = xTaskGetTickCount();

	for (;;)
	{
		const TickType_t elapsed = xTaskGetTickCount() - startTick;
		if (elapsed >= timeoutTicks)
		{
			stop(); // Stop the timer on timeout
			return -2;
		}
		const TickType_t remaining = timeoutTicks - elapsed;
		uint32_t flag = 0;
		if (xTaskNotifyWait(0, mask, &flag, remaining) == pdTRUE)
		{
			if ((flag & mask) != 0)
			{
				stop(); // Stop the timer after successful notification
				return 0;
			}
		}
		else
		{
			stop(); // Stop the timer on timeout
			return -2;
		}
	}
}

/**
 * \brief Handler for the timer trigger event.
 * \details Sends a notification or message to the task based on the settings.
 */
bool IRAM_ATTR CDelayTimer::timer()
{
	BaseType_t do_yield = pdFALSE;
	if (mEventType == ETimerEvent::Notify)
	{
		// Notify the task
		if (mTaskToNotify != nullptr)
			xTaskNotifyFromISR(mTaskToNotify, (1UL << mNotifyBit), eSetBits, &do_yield);
	}
	else
	{
		// Send a message to the task
		if (mTask != nullptr)
		{
			STaskMessage msg{};
			msg.msgID = mTimerCmd; // Set the message command
			if (mEventType == ETimerEvent::SendBack)
			{
				mTask->sendMessageFromISR(&msg, &do_yield); // Send to the back of the queue
			}
			else
			{
				mTask->sendMessageFrontFromISR(&msg, &do_yield); // Send to the front of the queue
			}
		}
	}
	return (do_yield == pdTRUE);
}
