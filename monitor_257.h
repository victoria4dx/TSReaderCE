// monitor_257.h - alarm texts of the Stream Monitor (StreamMonitor.c), also used by the control server
#ifndef MONITOR_257_H
#define MONITOR_257_H

#define MAX_ALARM_DATA 900
#define MAX_ALARM_TEXT 1100
void TranslateAlarmCode(char * szText, int nAlarmCode, int nAlarmSubcode, char * szData);

#endif MONITOR_257_H
