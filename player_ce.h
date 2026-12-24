// player_ce.h - finding and starting mpv (TSReader CE)
#ifndef PLAYER_CE_H
#define PLAYER_CE_H

// Any thread. FALSE if mpv isn't there
BOOL Player_Find(char * szPath, int nSize);
// Any thread. hInput and hOutput (may be NULL) have to be inheritable, the caller closes them. The result is the process or NULL
HANDLE Player_Start(WCHAR * szCommand, HANDLE hInput, HANDLE hOutput, DWORD dwPriorityClass);

#endif
