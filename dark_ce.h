// dark_ce.h - dark mode, see dark_ce.c
#ifndef DARK_CE_H
#define DARK_CE_H

void Dark_Start();						// before the first window
BOOL Dark_IsPossible();					// from Windows 10 1903 on
BOOL Dark_IsOn();
BOOL Dark_Set(BOOL f);					// changes the open windows of this thread too. FALSE: couldn't be saved
void Dark_Refresh();					// another program may have changed the setting: as Dark_Set(), but doesn't save it
void Dark_Thread();						// for another thread that opens windows, at its start
COLORREF Dark_Color(int nIndex);		// instead of GetSysColor()
COLORREF Dark_Text(COLORREF color);		// a text color that can be read on the dark background
HBRUSH Dark_Brush(int nIndex);			// instead of (HBRUSH)(nIndex + 1). Don't delete it

#endif
