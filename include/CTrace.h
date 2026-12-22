/*!
	\file
	\brief Error message output.
	\authors Bliznets R.A.(r.bliznets@gmail.com)
	\version 1.3.1.0
	\date 10.07.2020
	\details This header file defines macros and the CTraceList class for a flexible
			 logging system. It allows multiple loggers (implementing ITraceLog) to be
			 registered and called simultaneously for logging messages, errors, data,
			 and timing information. Macros provide convenient access to the global
			 traceLog instance.
*/

#pragma once // Include guard to prevent multiple inclusions of this header file

#include "sdkconfig.h" // Include configuration header (likely for ESP-IDF)
#include <stdint.h>	   // Include standard integer types
#include <type_traits> // Include for std::is_base_of_v, std::remove_reference_t
#include "ITraceLog.h" // Include interface definition for trace loggers
#include "CLock.h"	   // Include locking/synchronization mechanism
#include <list>		   // Include standard list container for managing loggers
#include "esp_log.h"   // Include ESP-IDF logging library
#include "esp_system.h" // Include for esp_restart

#ifdef CONFIG_COMPILER_CXX_RTTI
#include <typeinfo> // Include for runtime type information (RTTI) if enabled
#endif

#ifdef CONFIG_DEBUG_CODE
// Define macros for logging functionality when debugging is enabled

/// Output log message
/*!
  \param[in] str Message string.
*/
#define LOG(str) traceLog.log(str)

/// Output a message (using stopTime for timing context)
/*!
  \param[in] str Message std::string.
*/
#define PRINT(str) traceLog.stopTime(str.c_str(), 1)

/// Main trace method for informational messages
/*!
	\param[in] str Error message string.
	\param[in] code Error code.
	\param[in] reboot Reboot flag.
*/
#define TRACE(str, code, reboot) traceLog.trace((char *)str, code, ESP_LOG_INFO, reboot)

/// Main trace method for warnings
#define TRACE_W(str, code, reboot) traceLog.trace((char *)str, code, ESP_LOG_WARN, reboot)

/// Main trace method for errors
#define TRACE_E(str, code, reboot) traceLog.trace((char *)str, code, ESP_LOG_ERROR, reboot)

/// Print value in decimal
/*!
	\param[in] str Message string.
	\param[in] code Value to print.
*/
#define TDEC(str, code) traceLog.trace((char *)str, code, ESP_LOG_INFO, false)

/// Print value in hexadecimal
/*!
	\param[in] str Message string.
	\param[in] code Value to print.
*/
#define THEX(str, code)             \
	do                              \
	{                               \
		auto x = (code);            \
		traceLog.trace((str), &x, 1); \
	} while (0)

/// Main trace method from interrupt
/*!
	\param[in] str Error message string.
	\param[in] code Error code.
	\param[in|out] pxHigherPriorityTaskWoken Task switch flag.
*/
#define TRACE_FROM_ISR(str, code, pxHigherPriorityTaskWoken) traceLog.traceFromISR((char *)str, code, pxHigherPriorityTaskWoken)

/// Trace data array method
/*!
	\param[in] str Error message string.
	\param[in] data Pointer to the data array.
	\param[in] size Size of the data array.
*/
#define TRACEDATA(str, data, size) traceLog.trace(str, data, size)

/// Start stopwatch
#define STARTTIMESHOT() traceLog.startTime()

/// Record stopwatch time
/*!
	\param[in] str Message string.
*/
#define STOPTIMESHOT(str) traceLog.stopTime(str, 1)

/// Print time interval
/*!
	\param[in] str Name of the interval.
	\param[in] N Number for averaging.
*/
#define STOPTIME(str, N) traceLog.stopTime(str, N)

/// Add a tracer
/*!
	\param[in] log Tracer object (ITraceLog*).
*/
#define ADDLOG(log) traceLog.add(log)

/// Remove a tracer
/*!
	\param[in] log Tracer object (ITraceLog*).
*/
#define REMOVELOG(log) traceLog.remove(log)

/// Clear the list of tracers
#define CLEARLOGS() do { traceLog.clear(); } while (0)

/// Initialize trace system
#define INIT_TRACE() do { traceLog.init(); } while (0)

#ifdef CONFIG_COMPILER_CXX_RTTI
/// Print error from a class method using RTTI for the logger name.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_ERROR(s, x)                                       \
	do                                                          \
	{                                                           \
		if constexpr (std::is_base_of_v<ITraceLog, std::remove_reference_t<decltype(*this)>>) \
			ESP_LOGE(typeid(*this).name(), "%s: %d", (s), (int)(x)); \
		traceLog.trace((const char *)(s), (x), ESP_LOG_ERROR, false); \
	} while (0)

/// Print warning from a class method using RTTI for the logger name.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_WARNING(s, x)                                    \
	do                                                         \
	{                                                          \
		if constexpr (std::is_base_of_v<ITraceLog, std::remove_reference_t<decltype(*this)>>) \
			ESP_LOGW(typeid(*this).name(), "%s: %d", (s), (int)(x)); \
		traceLog.trace((const char *)(s), (x), ESP_LOG_WARN, false); \
	} while (0)
#else
/// Print error from a class method without RTTI, uses a generic name.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_ERROR(s, x)                                       \
	do                                                          \
	{                                                           \
		if constexpr (std::is_base_of_v<ITraceLog, std::remove_reference_t<decltype(*this)>>) \
			ESP_LOGE("Trace", "%s: %d", (s), (int)(x));         \
		traceLog.trace((const char *)(s), (x), ESP_LOG_ERROR, false); \
	} while (0)

/// Print warning from a class method without RTTI, uses a generic name.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_WARNING(s, x)                                    \
	do                                                         \
	{                                                          \
		if constexpr (std::is_base_of_v<ITraceLog, std::remove_reference_t<decltype(*this)>>) \
			ESP_LOGW("Trace", "%s: %d", (s), (int)(x));        \
		traceLog.trace((const char *)(s), (x), ESP_LOG_WARN, false); \
	} while (0)
#endif

#else // CONFIG_DEBUG_CODE is not defined

// Define empty macros if debugging is disabled to avoid overhead
#define LOG(str) do {} while (0)
#define PRINT(str) do {} while (0)

// Use ESP_LOG directly if global tracing is disabled
#define TRACE(str, code, reboot)                             \
	do                                                       \
	{                                                        \
		ESP_LOGI("*", "%ld: %s", (long)(code), (str));       \
		if (reboot)                                          \
		{                                                    \
			vTaskDelay(pdMS_TO_TICKS(1000));                 \
			esp_restart();                                   \
		}                                                    \
	} while (0)
#define TRACE_W(str, code, reboot)                           \
	do                                                       \
	{                                                        \
		ESP_LOGW("*", "%ld: %s", (long)(code), (str));       \
		if (reboot)                                          \
		{                                                    \
			vTaskDelay(pdMS_TO_TICKS(1000));                 \
			esp_restart();                                   \
		}                                                    \
	} while (0)
#define TRACE_E(str, code, reboot)                           \
	do                                                       \
	{                                                        \
		ESP_LOGE("*", "%ld: %s", (long)(code), (str));       \
		if (reboot)                                          \
		{                                                    \
			vTaskDelay(pdMS_TO_TICKS(1000));                 \
			esp_restart();                                   \
		}                                                    \
	} while (0)
#define TDEC(str, code) do { ESP_LOGI("*", "%ld: %s", (long)(code), (str)); } while (0)
#define THEX(str, code) do { ESP_LOGI("*", "0x%lx: %s", (unsigned long)(code), (str)); } while (0)
#define TRACE_FROM_ISR(str, code, pxHigherPriorityTaskWoken) do {} while (0) // No-op for ISR
#define TRACEDATA(str, data, size)                                                            \
	do                                                                                        \
	{                                                                                         \
		if (((data) != nullptr) && ((size) > 0))                                              \
			ESP_LOG_BUFFER_HEX((str) ? (str) : "*", (data), (size) * sizeof(*(data)));        \
	} while (0)

#define STARTTIMESHOT() do {} while (0)
#define STOPTIMESHOT(str) do {} while (0)
#define STOPTIME(str, N) do {} while (0)

#define ADDLOG(log) do {} while (0)
#define REMOVELOG(log) do {} while (0)
#define CLEARLOGS() do {} while (0)

#define INIT_TRACE() do {} while (0)

#ifdef CONFIG_COMPILER_CXX_RTTI
/// Print error from a class method (when global tracing is disabled) using RTTI.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_ERROR(s, x) do { ESP_LOGE(typeid(*this).name(), "%s: %d", (s), (int)(x)); } while (0)

/// Print warning from a class method (when global tracing is disabled) using RTTI.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_WARNING(s, x) do { ESP_LOGW(typeid(*this).name(), "%s: %d", (s), (int)(x)); } while (0)
#else
/// Print error from a class method (when global tracing is disabled) without RTTI.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_ERROR(s, x) do { ESP_LOGE("Trace", "%s: %d", (s), (int)(x)); } while (0)

/// Print warning from a class method (when global tracing is disabled) without RTTI.
/*!
	\param[in] s Error message string.
	\param[in] x Error code.
*/
#define TRACE_WARNING(s, x) do { ESP_LOGW("Trace", "%s: %d", (s), (int)(x)); } while (0)
#endif
#endif // CONFIG_DEBUG_CODE

/// Class for the list of registered tracers/loggers
/// @details This class aggregates multiple ITraceLog implementations. When a logging
///          method is called on CTraceList, it iterates through its internal list
///          and calls the corresponding method on each registered ITraceLog object.
///          It inherits from CLock to provide thread safety for the internal list
///          operations and iteration.
class CTraceList : public ITraceLog, public CLock
{
protected:
	struct SIsrLogger
	{
		ITraceLog *logger;
		ITraceLog::TraceFromISRFn fn;
	};
	static constexpr size_t MAX_ISR_LOGGERS = 8;

	/// List of registered tracer/loggers (pointers to ITraceLog).
	std::list<ITraceLog *> m_list;

	/// Spinlock-protected array of IRAM-safe ISR trace handlers (no std::list / Flash vtable in ISR).
	portMUX_TYPE mIsrMux = portMUX_INITIALIZER_UNLOCKED;
	SIsrLogger mIsrLoggers[MAX_ISR_LOGGERS] = {};
	size_t mIsrLoggerCount = 0;

public:
	/// Constructor
	/// @details Initializes base classes ITraceLog and CLock.
	///          Creates the mutex (mMutex) via CLock.
	CTraceList();

	/// Destructor
	/// @details Virtual destructor.
	virtual ~CTraceList();

	/// Initial default setup
	/// @details Adds default loggers (like CPrintLog or CTraceTask) based on
	///          compile-time configuration flags.
	void init();

	/// Virtual trace method
	/*!
	  \param[in] strError Error message string.
	  \param[in] errCode Error code.
	  \param[in] level Log level (e.g., ESP_LOG_INFO, ESP_LOG_WARN).
	  \param[in] reboot Reboot flag.
	*/
	virtual void trace(const char *strError, int32_t errCode, esp_log_level_t level, bool reboot) override;

	/// Virtual trace method from interrupt.
	/*!
	  \param[in] strError Error message string.
	  \param[in] errCode Error code.
	  \param[in|out] pxHigherPriorityTaskWoken Task switch flag.
	*/
	virtual void traceFromISR(const char *strError, int16_t errCode, BaseType_t *pxHigherPriorityTaskWoken) override;

	/// Virtual data array trace method (uint8_t)
	/*!
	  \param[in] strError Error message string.
	  \param[in] data Pointer to the data array.
	  \param[in] size Size of the data array.
	*/
	virtual void trace(const char *strError, uint8_t *data, uint32_t size) override;

	/// Virtual data array trace method (int8_t)
	/*!
	  \param[in] strError Error message string.
	  \param[in] data Pointer to the data array.
	  \param[in] size Size of the data array.
	*/
	virtual void trace(const char *strError, int8_t *data, uint32_t size) override;

	/// Virtual data array trace method (uint16_t)
	/*!
	  \param[in] strError Error message string.
	  \param[in] data Pointer to the data array.
	  \param[in] size Size of the data array.
	*/
	virtual void trace(const char *strError, uint16_t *data, uint32_t size) override;

	/// Virtual data array trace method (int16_t)
	/*!
	  \param[in] strError Error message string.
	  \param[in] data Pointer to the data array.
	  \param[in] size Size of the data array.
	*/
	virtual void trace(const char *strError, int16_t *data, uint32_t size) override;

	/// Virtual data array trace method (uint32_t)
	/*!
	  \param[in] strError Error message string.
	  \param[in] data Pointer to the data array.
	  \param[in] size Size of the data array.
	*/
	virtual void trace(const char *strError, uint32_t *data, uint32_t size) override;

	/// Virtual data array trace method (int32_t)
	/*!
	  \param[in] strError Error message string.
	  \param[in] data Pointer to the data array.
	  \param[in] size Size of the data array.
	*/
	virtual void trace(const char *strError, int32_t *data, uint32_t size) override;

	/// Print a message
	/*!
	  \param[in] str Message string.
	*/
	virtual void log(const char *str) override;

	/// Reset the time marker
	virtual void startTime() override;

	/// Print the time interval
	/*!
	  \param[in] str Name of the interval.
	  \param[in] n Number for averaging (default 1).
	*/
	virtual void stopTime(const char *str, uint32_t n = 1) override;

	/// Add a tracer to the list
	/*!
	  \param[in] log Tracer object (ITraceLog*).
	*/
	void add(ITraceLog *log);

	/// Remove a tracer from the list
	/*!
	  \param[in] log Tracer object (ITraceLog*) to remove.
	*/
	void remove(ITraceLog *log);

	/// Clear the list of tracers
	void clear();
};

#ifdef CONFIG_DEBUG_CODE
/// Global instance of the list of registered tracers/loggers.
extern CTraceList traceLog;
#endif
