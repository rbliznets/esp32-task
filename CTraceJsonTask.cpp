/*!
	\file
	\brief Class for outputting debug information in JSON format.
	\authors Bliznets R.A.(r.bliznets@gmail.com)
	\version 1.0.0.0
	\date 02.05.2024
*/

#include "CTraceJsonTask.h"
#include <cinttypes>
#include <cstring>

namespace
{

void appendJsonEscaped(std::string &out, const char *s)
{
	if (s == nullptr)
		return;
	for (; *s != '\0'; ++s)
	{
		const unsigned char c = static_cast<unsigned char>(*s);
		switch (c)
		{
		case '\"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
			break;
		case '\b':
			out += "\\b";
			break;
		case '\f':
			out += "\\f";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if (c < 0x20)
			{
				char buf[8];
				std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
				out += buf;
			}
			else
			{
				out += static_cast<char>(c);
			}
			break;
		}
	}
}

template <typename T>
inline T readUnaligned(const char *p)
{
	T val;
	std::memcpy(&val, p, sizeof(T));
	return val;
}

inline uint16_t bswap16(uint16_t x)
{
	return static_cast<uint16_t>((x >> 8) | (x << 8));
}

inline uint32_t bswap32(uint32_t x)
{
	return ((x & 0xff000000U) >> 24) |
		   ((x & 0x00ff0000U) >> 8) |
		   ((x & 0x0000ff00U) << 8) |
		   ((x & 0x000000ffU) << 24);
}

template <typename T, bool Indirect>
void extractTraceArray(char *data, uint64_t &ts, uint32_t &size, const T *&pdata, const char *&strError)
{
	ts = readUnaligned<uint64_t>(data);
	size = readUnaligned<uint32_t>(&data[8]);
	if constexpr (Indirect)
	{
		uintptr_t addr = readUnaligned<uintptr_t>(&data[12]);
		pdata = reinterpret_cast<const T *>(addr);
		strError = &data[12 + sizeof(uintptr_t)];
	}
	else
	{
		pdata = reinterpret_cast<const T *>(&data[12]);
		strError = &data[12 + (size * sizeof(T))];
	}
}

template <typename T, bool Indirect>
void formatJsonHexArray(char *headerBuf, std::string &out, char *data, const char *fmt)
{
	if (data == nullptr)
		return;
	uint64_t ts = 0;
	uint32_t size = 0;
	const T *pdata = nullptr;
	const char *strError = nullptr;
	extractTraceArray<T, Indirect>(data, ts, size, pdata, strError);
	(void)ts;

	out += ",\"value\":\"";
	appendJsonEscaped(out, strError);
	out += "\",\"data\":\"";
	if (pdata != nullptr)
	{
		for (uint32_t i = 0; i < size; i++)
		{
			if constexpr (sizeof(T) == 2)
				std::sprintf(headerBuf, fmt, static_cast<unsigned>(bswap16(static_cast<uint16_t>(pdata[i]))));
			else if constexpr (sizeof(T) == 4)
				std::sprintf(headerBuf, fmt, static_cast<unsigned long>(bswap32(static_cast<uint32_t>(pdata[i]))));
			else
				std::sprintf(headerBuf, fmt, static_cast<unsigned>(static_cast<uint8_t>(pdata[i])));
			out += headerBuf;
		}
	}
	out += "\"}}";
}

template <typename T, bool Indirect>
void formatJsonDecArray(char *headerBuf, std::string &out, char *data)
{
	if (data == nullptr)
		return;
	uint64_t ts = 0;
	uint32_t size = 0;
	const T *pdata = nullptr;
	const char *strError = nullptr;
	extractTraceArray<T, Indirect>(data, ts, size, pdata, strError);
	(void)ts;

	out += ",\"value\":\"";
	appendJsonEscaped(out, strError);
	out += "\",\"data\":[";
	if (pdata != nullptr)
	{
		for (uint32_t i = 0; i < size; i++)
		{
			if (i > 0)
				out += ',';
			if constexpr (sizeof(T) == 4)
				std::sprintf(headerBuf, "%ld", static_cast<long>(pdata[i]));
			else
				std::sprintf(headerBuf, "%d", static_cast<int>(pdata[i]));
			out += headerBuf;
		}
	}
	out += "]}}";
}

} // namespace

void CTraceJsonTask::printHeader(uint64_t time, uint32_t n)
{
	CTraceTask::printHeader(time, n);
	mAnswer = "{\"log\":{\"time\":\"";
	appendJsonEscaped(mAnswer, m_header);
	mAnswer += "\"";
}

void CTraceJsonTask::printString(char *data)
{
	if (data == nullptr)
		return;
	const uint64_t ts = readUnaligned<uint64_t>(data);
	const int32_t errCode = readUnaligned<int32_t>(&data[8]);
	const char level = data[12];
	const char *strError = &data[13];

	printHeader(ts);
	mAnswer += ",\"code\":";
	mAnswer += std::to_string(errCode);
	mAnswer += ",\"level\":";
	mAnswer += std::to_string(static_cast<int>(static_cast<unsigned char>(level)));
	mAnswer += ",\"value\":\"";
	appendJsonEscaped(mAnswer, strError);
	mAnswer += "\"}}";
}

void CTraceJsonTask::printS(char *str)
{
	mAnswer = "{\"log\":{\"value\":\"";
	appendJsonEscaped(mAnswer, str);
	mAnswer += "\"}}";
}

void CTraceJsonTask::printStop(char *data)
{
	if (data == nullptr)
		return;
	const uint64_t x = readUnaligned<uint64_t>(data);
	const int32_t n = readUnaligned<int32_t>(&data[8]);
	const char *str = &data[12];

	printHeader(x, n);
	mAnswer += ",\"value\":\"";
	appendJsonEscaped(mAnswer, str);
	mAnswer += "\"}}";
}

void CTraceJsonTask::printData8h(char *data)    { printHeader(readUnaligned<uint64_t>(data)); formatJsonHexArray<uint8_t, false>(m_header, mAnswer, data, "%02x"); }
void CTraceJsonTask::printData8h_2(char *data)  { printHeader(readUnaligned<uint64_t>(data)); formatJsonHexArray<uint8_t, true>(m_header, mAnswer, data, "%02x"); }
void CTraceJsonTask::printData8(char *data)     { printHeader(readUnaligned<uint64_t>(data)); formatJsonDecArray<int8_t, false>(m_header, mAnswer, data); }
void CTraceJsonTask::printData8_2(char *data)   { printHeader(readUnaligned<uint64_t>(data)); formatJsonDecArray<int8_t, true>(m_header, mAnswer, data); }
void CTraceJsonTask::printData16h(char *data)   { printHeader(readUnaligned<uint64_t>(data)); formatJsonHexArray<uint16_t, false>(m_header, mAnswer, data, "%04x"); }
void CTraceJsonTask::printData16h_2(char *data) { printHeader(readUnaligned<uint64_t>(data)); formatJsonHexArray<uint16_t, true>(m_header, mAnswer, data, "%04x"); }
void CTraceJsonTask::printData16(char *data)    { printHeader(readUnaligned<uint64_t>(data)); formatJsonDecArray<int16_t, false>(m_header, mAnswer, data); }
void CTraceJsonTask::printData16_2(char *data)  { printHeader(readUnaligned<uint64_t>(data)); formatJsonDecArray<int16_t, true>(m_header, mAnswer, data); }
void CTraceJsonTask::printData32h(char *data)   { printHeader(readUnaligned<uint64_t>(data)); formatJsonHexArray<uint32_t, false>(m_header, mAnswer, data, "%08lx"); }
void CTraceJsonTask::printData32h_2(char *data) { printHeader(readUnaligned<uint64_t>(data)); formatJsonHexArray<uint32_t, true>(m_header, mAnswer, data, "%08lx"); }
void CTraceJsonTask::printData32(char *data)    { printHeader(readUnaligned<uint64_t>(data)); formatJsonDecArray<int32_t, false>(m_header, mAnswer, data); }
void CTraceJsonTask::printData32_2(char *data)  { printHeader(readUnaligned<uint64_t>(data)); formatJsonDecArray<int32_t, true>(m_header, mAnswer, data); }
