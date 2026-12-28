// json_ce.h - small JSON reader and writer with fixed limits (TSReader CE)
//
// For data from the network: no globals, no recursion deeper than JSON_MAX_DEPTH, memory in proportion to the length of the text.
// Used by TSReaderRemote.exe and by TSReaderPro.exe
#ifndef JSON_CE_H
#define JSON_CE_H

#include <windows.h>

#define JSON_MAX_DEPTH 16			// objects and arrays inside each other
#define JSON_MAX_MEMBERS 1000		// names in one object

typedef enum {JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT} JSONTYPE;

typedef struct tagJSONVALUE
{
	JSONTYPE nType;
	int nLength;						// bytes of a string, number of values in an array or object
	const char * szName;				// in an object, otherwise NULL
	DWORD dwNameHash;
	struct tagJSONVALUE * pNext;		// next value of the same array or object
	union
	{
		BOOL fValue;
		double dValue;
		const char * szValue;			// UTF-8, ends with a zero and has none inside
		struct tagJSONVALUE * pFirst;	// array and object
	} u;
} JSONVALUE;

// NULL if the text isn't valid JSON: also for a name that comes twice in an object (two readers could see different values),
// invalid UTF-8, \u0000, or more than nMaxValues values. The text needn't end with a zero.
JSONVALUE * Json_Parse(const char * pText, int nLength, int nMaxValues);
void Json_Free(JSONVALUE * pRoot);		// what Json_Parse() returned, or NULL

// These accept NULL and values of another type, and then return the default
const JSONVALUE * Json_Get(const JSONVALUE * pObject, const char * szName);
const char * Json_GetString(const JSONVALUE * pObject, const char * szName, const char * szDefault);
double Json_GetNumber(const JSONVALUE * pObject, const char * szName, double dDefault);
BOOL Json_GetBool(const JSONVALUE * pObject, const char * szName, BOOL fDefault);
// FALSE if it's missing, not a whole number or not in the range
BOOL Json_GetInt(const JSONVALUE * pObject, const char * szName, __int64 nMin, __int64 nMax, __int64 * pnValue);
BOOL Json_ValueToInt(const JSONVALUE * pValue, __int64 nMin, __int64 nMax, __int64 * pnValue);

// The writer collects the text in memory. After an error (too long, no memory, nested too deep) everything is ignored until JsonW_Detach()
// returns NULL, so only that has to be checked
typedef struct tagJSONWRITER
{
	char * pText;
	int nLength, nAllocated, nMaxLength;
	int nDepth;
	BYTE bCount[JSON_MAX_DEPTH + 1];	// 0: nothing in this object or array yet
	BOOL fError;
} JSONWRITER;

void JsonW_Init(JSONWRITER * p, int nMaxLength);
char * JsonW_Detach(JSONWRITER * p, int * pnLength);	// free it with free(). Ends with a zero that isn't counted
void JsonW_Free(JSONWRITER * p);						// only if it isn't detached

// szName: NULL in an array and for the outermost value
void JsonW_Object(JSONWRITER * p, const char * szName);
void JsonW_EndObject(JSONWRITER * p);
void JsonW_Array(JSONWRITER * p, const char * szName);
void JsonW_EndArray(JSONWRITER * p);
void JsonW_String(JSONWRITER * p, const char * szName, const char * szValue);	// UTF-8, what isn't valid becomes U+FFFD
void JsonW_StringW(JSONWRITER * p, const char * szName, const WCHAR * szValue);
void JsonW_Int(JSONWRITER * p, const char * szName, __int64 nValue);
void JsonW_Number(JSONWRITER * p, const char * szName, double dValue, int nDecimals);	// nDecimals < 0: as many as needed
void JsonW_Bool(JSONWRITER * p, const char * szName, BOOL fValue);
void JsonW_Null(JSONWRITER * p, const char * szName);
void JsonW_Base64(JSONWRITER * p, const char * szName, const void * pData, int nLength);
void JsonW_Value(JSONWRITER * p, const char * szName, const JSONVALUE * pValue);		// a copy of something that was read

// Standard alphabet with padding, nothing else is accepted. Returns the number of bytes or -1
int Base64_Decode(const char * szText, void * pOutput, int nMaxOutput);

#endif
