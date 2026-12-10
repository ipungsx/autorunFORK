/*
 * USER Input processing
 *
 * Copyright 1993 Bob Amstadt
 * Copyright 1996 Albrecht Kleine
 * Copyright 1997 David Faure
 * Copyright 1998 Morten Welinder
 * Copyright 1998 Ulrich Weigand
 * Copyright 2012 Henri Verbeet
 * Copyright 2018 Zebediah Figura for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "user_private.h"
#include "dbt.h"
#include "wine/debug.h"
#include "wine/plugplay.h"

WINE_DEFAULT_DEBUG_CHANNEL(win);
WINE_DECLARE_DEBUG_CHANNEL(keyboard);

/***********************************************************************
 *           get_locale_kbd_layout
 */
static HKL get_locale_kbd_layout(void)
{
    ULONG_PTR layout;

    /* FIXME:
     *
     * layout = main_key_tab[kbd_layout].lcid;
     *
     * Winword uses return value of GetKeyboardLayout as a codepage
     * to translate ANSI keyboard messages to unicode. But we have
     * a problem with it: for instance Polish keyboard layout is
     * identical to the US one, and therefore instead of the Polish
     * locale id we return the US one.
     */

    layout = GetUserDefaultLCID();
    layout = MAKELONG( layout, layout );
    return (HKL)layout;
}


/***********************************************************************
 *		keybd_event (USER32.@)
 */
void WINAPI keybd_event( BYTE bVk, BYTE bScan,
                         DWORD dwFlags, ULONG_PTR dwExtraInfo )
{
    INPUT input;

    input.type = INPUT_KEYBOARD;
    input.ki.wVk = bVk;
    input.ki.wScan = bScan;
    input.ki.dwFlags = dwFlags;
    input.ki.time = 0;
    input.ki.dwExtraInfo = dwExtraInfo;
    NtUserSendInput( 1, &input, sizeof(input) );
}


/***********************************************************************
 *		mouse_event (USER32.@)
 */
void WINAPI mouse_event( DWORD dwFlags, DWORD dx, DWORD dy,
                         DWORD dwData, ULONG_PTR dwExtraInfo )
{
    INPUT input;

    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.mouseData = dwData;
    input.mi.dwFlags = dwFlags;
    input.mi.time = 0;
    input.mi.dwExtraInfo = dwExtraInfo;
    NtUserSendInput( 1, &input, sizeof(input) );
}


/***********************************************************************
 *		GetCursorPos (USER32.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetCursorPos( POINT *pt )
{
    return NtUserGetCursorPos( pt );
}


/**********************************************************************
 *		GetCapture (USER32.@)
 */
HWND WINAPI GetCapture(void)
{
    return (HWND)NtUserGetThreadState( UserThreadStateCaptureWindow );
}


/***********************************************************************
 *		GetInputState   (USER32.@)
 */
BOOL WINAPI GetInputState(void)
{
    return NtUserGetThreadState( UserThreadStateInputState );
}


/******************************************************************
 *              GetLastInputInfo (USER32.@)
 */
BOOL WINAPI GetLastInputInfo(PLASTINPUTINFO plii)
{
    TRACE("%p\n", plii);

    if (plii->cbSize != sizeof (*plii) )
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    plii->dwTime = NtUserGetLastInputTime();
    return TRUE;
}


/**********************************************************************
 *		VkKeyScanA (USER32.@)
 *
 * VkKeyScan translates an ANSI character to a virtual-key and shift code
 * for the current keyboard.
 * high-order byte yields :
 *	0	Unshifted
 *	1	Shift
 *	2	Ctrl
 *	3-5	Shift-key combinations that are not used for characters
 *	6	Ctrl-Alt
 *	7	Ctrl-Alt-Shift
 *	I.e. :	Shift = 1, Ctrl = 2, Alt = 4.
 * FIXME : works ok except for dead chars :
 * VkKeyScan '^'(0x5e, 94) ... got keycode 00 ... returning 00
 * VkKeyScan '`'(0x60, 96) ... got keycode 00 ... returning 00
 */
SHORT WINAPI VkKeyScanA(CHAR cChar)
{
    WCHAR wChar;

    if (IsDBCSLeadByte(cChar)) return -1;

    MultiByteToWideChar(CP_ACP, 0, &cChar, 1, &wChar, 1);
    return VkKeyScanW(wChar);
}

/******************************************************************************
 *		VkKeyScanW (USER32.@)
 */
SHORT WINAPI VkKeyScanW(WCHAR cChar)
{
    return NtUserVkKeyScanEx( cChar, NtUserGetKeyboardLayout(0) );
}

/**********************************************************************
 *		VkKeyScanExA (USER32.@)
 */
WORD WINAPI VkKeyScanExA(CHAR cChar, HKL dwhkl)
{
    WCHAR wChar;

    if (IsDBCSLeadByte(cChar)) return -1;

    MultiByteToWideChar(CP_ACP, 0, &cChar, 1, &wChar, 1);
    return NtUserVkKeyScanEx( wChar, dwhkl );
}

/**********************************************************************
 *		OemKeyScan (USER32.@)
 */
DWORD WINAPI OemKeyScan( WORD oem )
{
    WCHAR wchr;
    DWORD vkey, scan;
    char oem_char = LOBYTE( oem );

    if (!OemToCharBuffW( &oem_char, &wchr, 1 ))
        return -1;

    vkey = VkKeyScanW( wchr );
    scan = MapVirtualKeyW( LOBYTE( vkey ), MAPVK_VK_TO_VSC );
    if (!scan) return -1;

    vkey &= 0xff00;
    vkey <<= 8;
    return vkey | scan;
}

/******************************************************************************
 *		GetKeyboardType (USER32.@)
 */
INT WINAPI GetKeyboardType(INT nTypeFlag)
{
    TRACE_(keyboard)("(%d)\n", nTypeFlag);
    if (LOWORD(NtUserGetKeyboardLayout(0)) == MAKELANGID(LANG_JAPANESE, SUBLANG_JAPANESE_JAPAN))
    {
        /* scan code for `_', the key left of r-shift, in Japanese 106 keyboard */
        const UINT JP106_VSC_USCORE = 0x73;

        switch(nTypeFlag)
        {
        case 0:      /* Keyboard type */
            return 7;    /* Japanese keyboard */
        case 1:      /* Keyboard Subtype */
            /* Test keyboard mappings to detect Japanese keyboard */
            if (MapVirtualKeyW(VK_OEM_102, MAPVK_VK_TO_VSC) == JP106_VSC_USCORE
                && MapVirtualKeyW(JP106_VSC_USCORE, MAPVK_VSC_TO_VK) == VK_OEM_102)
                return 2;    /* Japanese 106 */
            else
                return 0;    /* AT-101 */
        case 2:      /* Number of F-keys */
            return 12;   /* It has 12 F-keys */
        }
    }
    else
    {
        switch(nTypeFlag)
        {
        case 0:      /* Keyboard type */
            return 4;    /* AT-101 */
        case 1:      /* Keyboard Subtype */
            return 0;    /* There are no defined subtypes */
        case 2:      /* Number of F-keys */
            return 12;   /* We're doing an 101 for now, so return 12 F-keys */
        }
    }
    WARN_(keyboard)("Unknown type\n");
    return 0;    /* The book says 0 here, so 0 */
}

/******************************************************************************
 *		MapVirtualKeyA (USER32.@)
 */
UINT WINAPI MapVirtualKeyA(UINT code, UINT maptype)
{
    return MapVirtualKeyExA( code, maptype, NtUserGetKeyboardLayout(0) );
}

/******************************************************************************
 *		MapVirtualKeyW (USER32.@)
 */
UINT WINAPI MapVirtualKeyW(UINT code, UINT maptype)
{
    return NtUserMapVirtualKeyEx( code, maptype, NtUserGetKeyboardLayout(0) );
}

/******************************************************************************
 *		MapVirtualKeyExA (USER32.@)
 */
UINT WINAPI MapVirtualKeyExA(UINT code, UINT maptype, HKL hkl)
{
    UINT ret;

    ret = NtUserMapVirtualKeyEx( code, maptype, hkl );
    if (maptype == MAPVK_VK_TO_CHAR)
    {
        BYTE ch = 0;
        WCHAR wch = ret;

        WideCharToMultiByte( CP_ACP, 0, &wch, 1, (LPSTR)&ch, 1, NULL, NULL );
        ret = ch;
    }
    return ret;
}

/****************************************************************************
 *		GetKBCodePage (USER32.@)
 */
UINT WINAPI GetKBCodePage(void)
{
    return GetOEMCP();
}

/****************************************************************************
 *		GetKeyboardLayoutNameA (USER32.@)
 */
BOOL WINAPI GetKeyboardLayoutNameA(LPSTR pszKLID)
{
    WCHAR buf[KL_NAMELENGTH];

    if (NtUserGetKeyboardLayoutName( buf ))
        return WideCharToMultiByte( CP_ACP, 0, buf, -1, pszKLID, KL_NAMELENGTH, NULL, NULL ) != 0;
    return FALSE;
}

/****************************************************************************
 *		GetKeyNameTextA (USER32.@)
 */
INT WINAPI GetKeyNameTextA(LONG lParam, LPSTR lpBuffer, INT nSize)
{
    WCHAR buf[256];
    INT ret;

    if (!nSize || !NtUserGetKeyNameText( lParam, buf, ARRAYSIZE(buf) ))
    {
        lpBuffer[0] = 0;
        return 0;
    }
    ret = WideCharToMultiByte(CP_ACP, 0, buf, -1, lpBuffer, nSize, NULL, NULL);
    if (!ret && nSize)
    {
        ret = nSize - 1;
        lpBuffer[ret] = 0;
    }
    else ret--;

    return ret;
}

/****************************************************************************
 *		ToUnicode (USER32.@)
 */
INT WINAPI ToUnicode( UINT virt, UINT scan, const BYTE *state, LPWSTR str, int size, UINT flags )
{
    return NtUserToUnicodeEx( virt, scan, state, str, size, flags, NtUserGetKeyboardLayout(0) );
}

/****************************************************************************
 *		ToAscii (USER32.@)
 */
INT WINAPI ToAscii( UINT virtKey, UINT scanCode, const BYTE *lpKeyState,
                    LPWORD lpChar, UINT flags )
{
    return ToAsciiEx( virtKey, scanCode, lpKeyState, lpChar, flags,
                      NtUserGetKeyboardLayout(0) );
}

/****************************************************************************
 *		ToAsciiEx (USER32.@)
 */
INT WINAPI ToAsciiEx( UINT virtKey, UINT scanCode, const BYTE *lpKeyState,
                      LPWORD lpChar, UINT flags, HKL dwhkl )
{
    WCHAR uni_chars[2];
    INT ret, n_ret;

    ret = NtUserToUnicodeEx( virtKey, scanCode, lpKeyState, uni_chars, 2, flags, dwhkl );
    if (ret < 0) n_ret = 1; /* FIXME: make ToUnicode return 2 for dead chars */
    else n_ret = ret;
    WideCharToMultiByte(CP_ACP, 0, uni_chars, n_ret, (LPSTR)lpChar, 2, NULL, NULL);
    return ret;
}

/**********************************************************************
 *		BlockInput (USER32.@)
 */
BOOL WINAPI BlockInput(BOOL fBlockIt)
{
    FIXME_(keyboard)("(%d): stub\n", fBlockIt);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);

    return FALSE;
}


/***********************************************************************
 *		LoadKeyboardLayoutW (USER32.@)
 */
HKL WINAPI LoadKeyboardLayoutW( const WCHAR *name, UINT flags )
{
    WCHAR layout_path[MAX_PATH], value[5];
    LCID locale = GetUserDefaultLCID();
    DWORD id, value_size, tmp;
    HKEY hkey;
    HKL layout;

    FIXME_(keyboard)( "name %s, flags %x, semi-stub!\n", debugstr_w( name ), flags );

    tmp = wcstoul( name, NULL, 16 );
    if (HIWORD( tmp )) layout = UlongToHandle( tmp );
    else layout = UlongToHandle( MAKELONG( LOWORD( tmp ), LOWORD( tmp ) ) );

    if (!((UINT_PTR)layout >> 28)) id = LOWORD( tmp );
    else id = HIWORD( layout ); /* IME or aliased layout */

    wcscpy( layout_path, L"System\\CurrentControlSet\\Control\\Keyboard Layouts\\" );
    wcscat( layout_path, name );

    if (!RegOpenKeyW( HKEY_LOCAL_MACHINE, layout_path, &hkey ))
    {
        value_size = sizeof(value);
        if (!RegGetValueW( hkey, NULL, L"Layout Id", RRF_RT_REG_SZ, NULL, (void *)&value, &value_size ))
            id = 0xf000 | (wcstoul( value, NULL, 16 ) & 0xfff);

        RegCloseKey( hkey );
    }

    layout = UlongToHandle( MAKELONG( locale, id ) );
    if ((flags & KLF_ACTIVATE) && NtUserActivateKeyboardLayout( layout, 0 )) return layout;

    /* FIXME: semi-stub: returning default layout */
    return get_locale_kbd_layout();
}

/***********************************************************************
 *		LoadKeyboardLayoutA (USER32.@)
 */
HKL WINAPI LoadKeyboardLayoutA(LPCSTR pwszKLID, UINT Flags)
{
    HKL ret;
    UNICODE_STRING pwszKLIDW;

    if (pwszKLID) RtlCreateUnicodeStringFromAsciiz(&pwszKLIDW, pwszKLID);
    else pwszKLIDW.Buffer = NULL;

    ret = LoadKeyboardLayoutW(pwszKLIDW.Buffer, Flags);
    RtlFreeUnicodeString(&pwszKLIDW);
    return ret;
}


/***********************************************************************
 *		LoadKeyboardLayoutEx (USER32.@)
 */
HKL WINAPI LoadKeyboardLayoutEx( HKL layout, const WCHAR *name, UINT flags )
{
    FIXME_(keyboard)( "layout %p, name %s, flags %x, semi-stub!\n", layout, debugstr_w( name ), flags );

    if (!layout) return NULL;
    return LoadKeyboardLayoutW( name, flags );
}

/***********************************************************************
 *		UnloadKeyboardLayout (USER32.@)
 */
BOOL WINAPI UnloadKeyboardLayout( HKL layout )
{
    FIXME_(keyboard)( "layout %p, stub!\n", layout );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}


static DWORD CALLBACK devnotify_window_callbackW(HANDLE handle, DWORD flags, DEV_BROADCAST_HDR *header)
{
    SendMessageTimeoutW(handle, WM_DEVICECHANGE, flags, (LPARAM)header, SMTO_ABORTIFHUNG, 2000, NULL);
    return 0;
}

static DWORD CALLBACK devnotify_window_callbackA(HANDLE handle, DWORD flags, DEV_BROADCAST_HDR *header)
{
    if (flags & 0x8000)
    {
        switch (header->dbch_devicetype)
        {
        case DBT_DEVTYP_DEVICEINTERFACE:
        {
            const DEV_BROADCAST_DEVICEINTERFACE_W *ifaceW = (const DEV_BROADCAST_DEVICEINTERFACE_W *)header;
            size_t lenW = wcslen( ifaceW->dbcc_name );
            DEV_BROADCAST_DEVICEINTERFACE_A *ifaceA;
            DWORD lenA;

            if (!(ifaceA = malloc( offsetof(DEV_BROADCAST_DEVICEINTERFACE_A, dbcc_name[lenW * 3 + 1]) )))
                return 0;
            lenA = WideCharToMultiByte( CP_ACP, 0, ifaceW->dbcc_name, lenW + 1,
                                        ifaceA->dbcc_name, lenW * 3 + 1, NULL, NULL );

            ifaceA->dbcc_size = offsetof(DEV_BROADCAST_DEVICEINTERFACE_A, dbcc_name[lenA + 1]);
            ifaceA->dbcc_devicetype = ifaceW->dbcc_devicetype;
            ifaceA->dbcc_reserved = ifaceW->dbcc_reserved;
            ifaceA->dbcc_classguid = ifaceW->dbcc_classguid;
            SendMessageTimeoutA( handle, WM_DEVICECHANGE, flags, (LPARAM)ifaceA, SMTO_ABORTIFHUNG, 2000, NULL );
            free( ifaceA );
            return 0;
        }

        case DBT_DEVTYP_HANDLE:
        {
            const DEV_BROADCAST_HANDLE *handleW = (const DEV_BROADCAST_HANDLE *)header;
            UINT sizeW = handleW->dbch_size - offsetof(DEV_BROADCAST_HANDLE, dbch_data[0]), len, offset;
            DEV_BROADCAST_HANDLE *handleA;

            if (!(handleA = malloc( offsetof(DEV_BROADCAST_HANDLE, dbch_data[sizeW * 3 + 1]) ))) return 0;
            memcpy( handleA, handleW, offsetof(DEV_BROADCAST_HANDLE, dbch_data[0]) );
            offset = min( sizeW, handleW->dbch_nameoffset );

            memcpy( handleA->dbch_data, handleW->dbch_data, offset );
            len = WideCharToMultiByte( CP_ACP, 0, (WCHAR *)(handleW->dbch_data + offset), (sizeW - offset) / sizeof(WCHAR),
                                       (char *)handleA->dbch_data + offset, sizeW * 3 + 1 - offset, NULL, NULL );
            handleA->dbch_size = offsetof(DEV_BROADCAST_HANDLE, dbch_data[offset + len + 1]);

            SendMessageTimeoutA( handle, WM_DEVICECHANGE, flags, (LPARAM)handleA, SMTO_ABORTIFHUNG, 2000, NULL );
            free( handleA );
            return 0;
        }

        case DBT_DEVTYP_OEM:
            break;
        default:
            FIXME( "unimplemented W to A mapping for %#lx\n", header->dbch_devicetype );
        }
    }

    SendMessageTimeoutA( handle, WM_DEVICECHANGE, flags, (LPARAM)header, SMTO_ABORTIFHUNG, 2000, NULL );
    return 0;
}

static DWORD CALLBACK devnotify_service_callback(HANDLE handle, DWORD flags, DEV_BROADCAST_HDR *header)
{
    FIXME("Support for service handles is not yet implemented!\n");
    return 0;
}

/***********************************************************************
 *		RegisterDeviceNotificationA (USER32.@)
 *
 * See RegisterDeviceNotificationW.
 */
HDEVNOTIFY WINAPI RegisterDeviceNotificationA( HANDLE handle, void *filter, DWORD flags )
{
    return RegisterDeviceNotificationW( handle, filter, flags );
}

/***********************************************************************
 *		RegisterDeviceNotificationW (USER32.@)
 */
HDEVNOTIFY WINAPI RegisterDeviceNotificationW( HANDLE handle, void *filter, DWORD flags )
{
    DEV_BROADCAST_HDR *header = filter;
    device_notify_callback callback;

    TRACE("handle %p, filter %p, flags %#lx\n", handle, filter, flags);

    if (flags & ~(DEVICE_NOTIFY_SERVICE_HANDLE | DEVICE_NOTIFY_ALL_INTERFACE_CLASSES))
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
    }

    if (!(flags & DEVICE_NOTIFY_SERVICE_HANDLE) && !IsWindow( handle ))
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
    }

    if (flags & DEVICE_NOTIFY_SERVICE_HANDLE)
        callback = devnotify_service_callback;
    else if (IsWindowUnicode( handle ))
        callback = devnotify_window_callbackW;
    else
        callback = devnotify_window_callbackA;

    if (!header)
    {
        DEV_BROADCAST_HDR dummy = {0};
        return I_ScRegisterDeviceNotification( handle, &dummy, callback );
    }
    if (header->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE)
    {
        DEV_BROADCAST_DEVICEINTERFACE_W iface = *(DEV_BROADCAST_DEVICEINTERFACE_W *)header;

        if (flags & DEVICE_NOTIFY_ALL_INTERFACE_CLASSES)
            iface.dbcc_size = offsetof( DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_classguid );
        else
            iface.dbcc_size = offsetof( DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name );

        return I_ScRegisterDeviceNotification( handle, (DEV_BROADCAST_HDR *)&iface, callback );
    }
    if (header->dbch_devicetype == DBT_DEVTYP_HANDLE)
        return I_ScRegisterDeviceNotification( handle, header, callback );

    FIXME( "type %#lx not implemented\n", header->dbch_devicetype );
    SetLastError( ERROR_INVALID_DATA );
    return NULL;
}

/***********************************************************************
 *		UnregisterDeviceNotification (USER32.@)
 */
BOOL WINAPI UnregisterDeviceNotification( HDEVNOTIFY handle )
{
    TRACE("%p\n", handle);

    return I_ScUnregisterDeviceNotification( handle );
}

/***********************************************************************
 *              GetRawInputDeviceInfoA   (USER32.@)
 */
UINT WINAPI GetRawInputDeviceInfoA( HANDLE device, UINT command, void *data, UINT *size )
{
    TRACE( "device %p, command %#x, data %p, size %p.\n", device, command, data, size );

    /* RIDI_DEVICENAME size is in chars, not bytes */
    if (command == RIDI_DEVICENAME)
    {
        WCHAR *nameW;
        UINT ret, sizeW;

        if (!size) return ~0U;

        sizeW = *size;

        if (data && sizeW > 0)
            nameW = HeapAlloc( GetProcessHeap(), 0, sizeof(WCHAR) * sizeW );
        else
            nameW = NULL;

        ret = NtUserGetRawInputDeviceInfo( device, command, nameW, &sizeW );

        if (ret && ret != ~0U)
            WideCharToMultiByte( CP_ACP, 0, nameW, -1, data, *size, NULL, NULL );

        *size = sizeW;

        HeapFree( GetProcessHeap(), 0, nameW );

        return ret;
    }

    return NtUserGetRawInputDeviceInfo( device, command, data, size );
}

/***********************************************************************
 *              DefRawInputProc   (USER32.@)
 */
LRESULT WINAPI DefRawInputProc( RAWINPUT **data, INT data_count, UINT header_size )
{
    TRACE( "data %p, data_count %d, header_size %u.\n", data, data_count, header_size );

    return header_size == sizeof(RAWINPUTHEADER) ? 0 : -1;
}

/*****************************************************************************
 * CloseTouchInputHandle (USER32.@)
 */
BOOL WINAPI CloseTouchInputHandle( HTOUCHINPUT handle )
{
    FIXME( "handle %p stub!\n", handle );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/*****************************************************************************
 * GetTouchInputInfo (USER32.@)
 */
BOOL WINAPI GetTouchInputInfo( HTOUCHINPUT handle, UINT count, TOUCHINPUT *ptr, int size )
{
    FIXME( "handle %p, count %u, ptr %p, size %u stub!\n", handle, count, ptr, size );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/**********************************************************************
 * IsTouchWindow (USER32.@)
 */
BOOL WINAPI IsTouchWindow( HWND hwnd, ULONG *flags )
{
    FIXME( "hwnd %p, flags %p stub!\n", hwnd, flags );
    return FALSE;
}

/*****************************************************************************
 * RegisterTouchWindow (USER32.@)
 */
BOOL WINAPI RegisterTouchWindow( HWND hwnd, ULONG flags )
{
    FIXME( "hwnd %p, flags %#lx stub!\n", hwnd, flags );
    return TRUE;
}

/*****************************************************************************
 * UnregisterTouchWindow (USER32.@)
 */
BOOL WINAPI UnregisterTouchWindow( HWND hwnd )
{
    FIXME( "hwnd %p stub!\n", hwnd );
    return TRUE;
}

/*****************************************************************************
 * GetGestureInfo (USER32.@)
 */
BOOL WINAPI CloseGestureInfoHandle( HGESTUREINFO handle )
{
    FIXME( "handle %p stub!\n", handle );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/*****************************************************************************
 * GetGestureInfo (USER32.@)
 */
BOOL WINAPI GetGestureExtraArgs( HGESTUREINFO handle, UINT count, BYTE *args )
{
    FIXME( "handle %p, count %u, args %p stub!\n", handle, count, args );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/*****************************************************************************
 * GetGestureInfo (USER32.@)
 */
BOOL WINAPI GetGestureInfo( HGESTUREINFO handle, GESTUREINFO *ptr )
{
    FIXME( "handle %p, ptr %p stub!\n", handle, ptr );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/*****************************************************************************
 * GetGestureConfig (USER32.@)
 */
BOOL WINAPI GetGestureConfig( HWND hwnd, DWORD reserved, DWORD flags, UINT *count,
                              GESTURECONFIG *config, UINT size )
{
    FIXME( "handle %p, reserved %#lx, flags %#lx, count %p, config %p, size %u stub!\n",
           hwnd, reserved, flags, count, config, size );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/**********************************************************************
 * SetGestureConfig (USER32.@)
 */
BOOL WINAPI SetGestureConfig( HWND hwnd, DWORD reserved, UINT count,
                              GESTURECONFIG *config, UINT size )
{
    FIXME( "handle %p, reserved %#lx, count %u, config %p, size %u stub!\n",
           hwnd, reserved, count, config, size );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

BOOL WINAPI GetPointerDeviceProperties( HANDLE device, UINT32 *count,
                                        POINTER_DEVICE_PROPERTY *properties)
{
    FIXME( "device %p, count %p, info %p stub!\n", device, count, properties );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

BOOL WINAPI GetPointerPenInfo( UINT32 id, POINTER_PEN_INFO *info )
{
    UINT32 count = 1;

    TRACE( "id %u, info %p\n", id, info );

    return NtUserGetPointerInfoList( id, PT_PEN, 0, 0, sizeof(*info), &count, &count, info );
}

BOOL WINAPI GetPointerTouchInfo( UINT32 id, POINTER_TOUCH_INFO *info )
{
    UINT32 count = 1;

    TRACE( "id %u, info %p stub!\n", id, info );

    return NtUserGetPointerInfoList( id, PT_TOUCH, 0, 0, sizeof(*info), &count, &count, info );
}

BOOL WINAPI GetRawPointerDeviceData( UINT32 id, UINT32 hist_count, UINT32 prop_count,
                                     POINTER_DEVICE_PROPERTY *properties, LONG *values )
{
    FIXME( "id %u, count %u, prop_count %u, properties %p, values %p stub!\n",
           id, hist_count, prop_count, properties, values );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

BOOL WINAPI GetPointerTouchInfoHistory( UINT32 id, UINT32 *count, POINTER_TOUCH_INFO *info )
{
    UINT32 pointers = 1;

    TRACE( "id %u, count %p, info %p\n", id, count, info );

    return NtUserGetPointerInfoList( id, PT_TOUCH, 0, 0, sizeof(*info), count, &pointers, info );
}

BOOL WINAPI GetPointerPenInfoHistory( UINT32 id, UINT32 *count, POINTER_PEN_INFO *info )
{
    UINT32 pointers = 1;

    TRACE( "id %u, count %p, info %p\n", id, count, info );

    return NtUserGetPointerInfoList( id, PT_PEN, 0, 0, sizeof(*info), count, &pointers, info );
}

BOOL WINAPI GetPointerFrameTouchInfo( UINT32 id, UINT32 *count, POINTER_TOUCH_INFO *info )
{
    UINT32 entries = 1;

    TRACE( "id %u, count %p, info %p\n", id, count, info );

    return NtUserGetPointerInfoList( id, PT_TOUCH, 0, 0, sizeof(*info), &entries, count, info );
}

BOOL WINAPI GetPointerFramePenInfo( UINT32 id, UINT32 *count, POINTER_PEN_INFO *info )
{
    UINT32 entries = 1;

    TRACE( "id %u, count %p, info %p\n", id, count, info );

    return NtUserGetPointerInfoList( id, PT_PEN, 0, 0, sizeof(*info), &entries, count, info );
}

BOOL WINAPI GetPointerFrameTouchInfoHistory( UINT32 id, UINT32 *entries, UINT32 *pointers, POINTER_TOUCH_INFO *info )
{
    TRACE( "id %u, entries %p, pointers %p, info %p\n", id, entries, pointers, info );
    return NtUserGetPointerInfoList( id, PT_TOUCH, 0, 0, sizeof(*info), entries, pointers, info );
}

BOOL WINAPI GetPointerFramePenInfoHistory( UINT32 id, UINT32 *entries, UINT32 *pointers, POINTER_PEN_INFO *info )
{
    TRACE( "id %u, entries %p, pointers %p, info %p\n", id, entries, pointers, info );
    return NtUserGetPointerInfoList( id, PT_PEN, 0, 0, sizeof(*info), entries, pointers, info );
}


/*******************************************************************
 *           GetActiveWindow  (USER32.@)
 */
HWND WINAPI GetActiveWindow(void)
{
    return (HWND)NtUserGetThreadState( UserThreadStateActiveWindow );
}


/*****************************************************************
 *           GetFocus  (USER32.@)
 */
HWND WINAPI GetFocus(void)
{
    return (HWND)NtUserGetThreadState( UserThreadStateFocusWindow );
}


/*******************************************************************
 *           SetShellWindow (USER32.@)
 */
BOOL WINAPI SetShellWindow( HWND hwnd )
{
    return NtUserSetShellWindowEx( hwnd, hwnd );
}


/*******************************************************************
 *           GetShellWindow (USER32.@)
 */
HWND WINAPI GetShellWindow(void)
{
    return NtUserGetShellWindow();
}


/***********************************************************************
 *           GetProgmanWindow (USER32.@)
 */
HWND WINAPI GetProgmanWindow(void)
{
    return NtUserGetProgmanWindow();
}


/***********************************************************************
 *           GetTaskmanWindow (USER32.@)
 */
HWND WINAPI GetTaskmanWindow(void)
{
    return NtUserGetTaskmanWindow();
}

HSYNTHETICPOINTERDEVICE WINAPI CreateSyntheticPointerDevice(POINTER_INPUT_TYPE type, ULONG max_count, POINTER_FEEDBACK_MODE mode)
{
    FIXME( "type %ld, max_count %ld, mode %d stub!\n", type, max_count, mode);
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return NULL;
}

/***********************************************************************
 *           DelegateInput (USER32.@)
 *
 * Undocumented. Function prototype might be wrong.
 */
UINT_PTR WINAPI DelegateInput(void *p1, void *p2, void *p3, void *p4, void *p5, void *p6)
{
    FIXME( "p1 %p p2 %p p3 %p p4 %p p5 %p p6 %p stub!\n", p1, p2, p3, p4, p5, p6 );
    return 1;
}

/***********************************************************************
 *           UndelegateInput (USER32.@)
 *
 * Undocumented. Function prototype might be wrong.
 */
void WINAPI UndelegateInput(void *p1, void *p2)
{
    FIXME( "p1 %p p2 %p stub!\n", p1, p2 );
}

/* Autorun: mouse look for programs that recentre the cursor every frame.
 *
 * F.E.A.R. 2 turns its view by how far WM_MOUSEMOVE says the cursor went
 * from where it last put it with SetCursorPos, every frame. On the Switch the
 * stick's motion and those warps race in the runtime: the motion is lost, and
 * now and then the cursor jumps by hundreds of pixels at once. So for such a
 * program the warps are not passed on. The cursor moves freely, as it does in
 * the program's menus, and the mouse messages it reads are rewritten to the
 * position it expects: where it last warped to, plus the motion since. Near
 * the screen's edge the cursor is put back in the middle, and that one jump
 * is left out of the motion. When the program stops warping (a menu), the
 * messages go through unchanged again. */

#define ML_SYNTH        0x8000
#define ML_IDLE_MS      300
#define ML_RESYNC_MS    250

static int ml_state = -1;          /* -1 not checked, 0 off, 1 on */
static BOOL ml_active;
static DWORD ml_last_warp;
static POINT ml_virtual;           /* where the program thinks the cursor is */
static POINT ml_last;              /* last real position accounted for */
static BOOL ml_resync;             /* a recentring warp is on its way */
static POINT ml_resync_pt;
static DWORD ml_resync_time;
static LONG ml_recentred, ml_logged, ml_warps, ml_moves;
static LONG ml_sum_x, ml_sum_y;
static HWND ml_hwnd;
static BOOL ml_synth_pending;
static DWORD ml_synth_time;

static BOOL ml_enabled(void)
{
    if (ml_state < 0)
    {
        WCHAR path[MAX_PATH], *name;
        DWORD len = GetModuleFileNameW( NULL, path, ARRAY_SIZE(path) );

        ml_state = 0;
        if (len && len < ARRAY_SIZE(path))
        {
            name = wcsrchr( path, '\\' );
            name = name ? name + 1 : path;
            if (!wcsicmp( name, L"FEAR2.exe" )) ml_state = 1;
        }
        if (ml_state) ERR( "mouse look: warps of %s are kept from the cursor\n", debugstr_w( path ) );
    }
    return ml_state > 0;
}

/* Autorun builds before the display driver flushed its mouse motion (the
 * upstream fix of 2026-10-12, commit 0cc936d1) leave the stick's relative
 * motion collected in win32u, sent on only with the next click or touch: a
 * view turned by the mouse does not move, then jumps. A
 * MOUSEEVENTF_MOVE_NOCOALESCE through the same call the driver uses sends what
 * was collected; with nothing collected it sends nothing. The collection is
 * the calling thread's, the one whose message check ran the driver, so the
 * flush is made from each thread that reads messages, a few milliseconds
 * apart at most. The call goes through the WoW64 thunk as it is, so the
 * INPUT is laid out the 64-bit way. */
void autorun_mouse_flush(void)
{
    static DWORD last[64];
    static LONG flushes;
    struct
    {
        DWORD type;
        DWORD pad;
        LONG dx, dy;
        DWORD mouseData, dwFlags, time;
        DWORD pad2;
        ULONGLONG extra;
    } input64;
    struct
    {
        UINT flags;
        ULONG input;
        ULONG lparam;
    } params;
    DWORD now = GetTickCount(), *slot = &last[(GetCurrentThreadId() >> 2) & 63];

    C_ASSERT( sizeof(input64) == 40 );
    if (now - *slot < 4) return;
    *slot = now;
    memset( &input64, 0, sizeof(input64) );
    input64.type = INPUT_MOUSE;
    input64.dwFlags = MOUSEEVENTF_MOVE_NOCOALESCE;
    params.flags = 0;
    params.input = (ULONG)(ULONG_PTR)&input64;
    params.lparam = 0;
    NtUserCallHwndParam( 0, (UINT_PTR)&params, NtUserCallHwndParam_SendHardwareInput );
    if (InterlockedIncrement( &flushes ) == 1) ERR( "flushing the display driver's collected mouse motion\n" );
}

BOOL WINAPI SetCursorPos( INT x, INT y )
{
    POINT real;
    DWORD now;
    int width, height;

    if (!ml_enabled()) return NtUserSetCursorPos( x, y );

    now = GetTickCount();
    NtUserGetCursorPos( &real );
    if (!ml_active || now - ml_last_warp > ML_IDLE_MS)
    {
        ml_active = TRUE;
        ml_last = real;
        ml_resync = FALSE;
        if (InterlockedIncrement( &ml_logged ) <= 10)
            ERR( "mouse look on: program warps to %d,%d, cursor at %ld,%ld\n", x, y, real.x, real.y );
    }
    ml_last_warp = now;
    if (!(++ml_warps % 600))
        ERR( "mouse look: %ld warps, %ld mouse messages moved the view by %ld,%ld in all; cursor at %ld,%ld\n",
             ml_warps, ml_moves, ml_sum_x, ml_sum_y, real.x, real.y );
    ml_virtual.x = x;
    ml_virtual.y = y;
    if (ml_synth_pending && now - ml_synth_time > 200) ml_synth_pending = FALSE;
    if (!ml_synth_pending)
    {
        HWND hwnd = ml_hwnd && IsWindow( ml_hwnd ) ? ml_hwnd : GetActiveWindow();
        POINT client = { x, y };

        if (hwnd && ScreenToClient( hwnd, &client ) &&
            PostMessageW( hwnd, WM_MOUSEMOVE, ML_SYNTH, MAKELPARAM( (WORD)(short)client.x, (WORD)(short)client.y ) ))
            ml_synth_pending = TRUE, ml_synth_time = now;
    }

    if (ml_resync && now - ml_resync_time > ML_RESYNC_MS)
    {
        ml_last = real;
        ml_resync = FALSE;
    }
    width = GetSystemMetrics( SM_CXSCREEN );
    height = GetSystemMetrics( SM_CYSCREEN );
    if (!ml_resync && width > 0 && height > 0 &&
        (real.x < width / 8 || real.x >= width - width / 8 ||
         real.y < height / 6 || real.y >= height - height / 6))
    {
        ml_resync = TRUE;
        ml_resync_pt.x = width / 2;
        ml_resync_pt.y = height / 2;
        ml_resync_time = now;
        NtUserSetCursorPos( ml_resync_pt.x, ml_resync_pt.y );
        if (InterlockedIncrement( &ml_recentred ) <= 5 || !(ml_recentred % 100))
            ERR( "mouse look: cursor at %ld,%ld, back to the middle (%ld times)\n", real.x, real.y, ml_recentred );
    }
    return TRUE;
}

/* A program's SetCursorPos makes Windows queue a WM_MOUSEMOVE at the new
 * place; F.E.A.R. 2 keeps the last position it was told about and turns by
 * its distance from the centre every frame until told otherwise. With the
 * warp kept from the cursor that message is posted here instead, marked so
 * that it is passed on as it is. */

static void ml_log_input( const MSG *msg, BOOL remove )
{
    static LONG keys_logged, moves_on, moves_off;

    if (!remove) return;
    if ((msg->message == WM_KEYDOWN || msg->message == WM_KEYUP ||
         msg->message == WM_SYSKEYDOWN || msg->message == WM_SYSKEYUP) && keys_logged < 200)
    {
        keys_logged++;
        ERR( "input: %s vk %#Ix at %lu\n", msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP ? "up" : "down",
             msg->wParam, msg->time );
    }
    else if (msg->message == WM_MOUSEMOVE && !(msg->wParam & ML_SYNTH) &&
             (ml_active ? moves_on++ < 300 : moves_off++ < 40))
    {
        ERR( "input: mouse at %ld,%ld at %lu (look %s)\n", msg->pt.x, msg->pt.y, msg->time,
             ml_active ? "on" : "off" );
    }
}

void autorun_mouselook_filter( MSG *msg, BOOL remove )
{
    POINT p, last, virt;
    LONG client_x, client_y;

    if (ml_state <= 0) return;
    ml_log_input( msg, remove );
    if (msg->message == WM_MOUSEMOVE && (msg->wParam & ML_SYNTH))
    {
        /* Ours: the place the program warped to, in its window. */
        msg->wParam &= ~ML_SYNTH;
        msg->pt.x = ml_virtual.x;
        msg->pt.y = ml_virtual.y;
        if (remove) ml_synth_pending = FALSE;
        return;
    }
    if (!ml_active) return;
    if (msg->message < WM_MOUSEFIRST || msg->message > WM_MOUSELAST ||
        msg->message == WM_MOUSEWHEEL || msg->message == WM_MOUSEHWHEEL) return;
    if (GetTickCount() - ml_last_warp > ML_IDLE_MS)
    {
        ml_active = FALSE;
        if (InterlockedIncrement( &ml_logged ) <= 10) ERR( "mouse look off: the program stopped warping\n" );
        return;
    }
    if (msg->hwnd) ml_hwnd = msg->hwnd;

    p = msg->pt;
    last = ml_last;
    if (ml_resync)
    {
        int near_target = abs( p.x - ml_resync_pt.x ) <= 40 && abs( p.y - ml_resync_pt.y ) <= 40;
        int far_from_last = abs( p.x - last.x ) > 80 || abs( p.y - last.y ) > 80;

        /* The recentring warp itself, maybe with some motion merged into it:
         * count from the middle, not from where the cursor was. */
        if (near_target && (far_from_last || (p.x == ml_resync_pt.x && p.y == ml_resync_pt.y)))
        {
            last = ml_resync_pt;
            if (remove) ml_resync = FALSE;
        }
    }

    virt.x = ml_virtual.x + (p.x - last.x);
    virt.y = ml_virtual.y + (p.y - last.y);
    if (remove)
    {
        if (p.x != last.x || p.y != last.y)
        {
            ml_moves++;
            ml_sum_x += p.x - last.x;
            ml_sum_y += p.y - last.y;
        }
        ml_virtual = virt;
        ml_last = p;
    }

    client_x = (short)LOWORD( msg->lParam ) - p.x;
    client_y = (short)HIWORD( msg->lParam ) - p.y;
    msg->lParam = MAKELPARAM( (WORD)(short)(virt.x + client_x), (WORD)(short)(virt.y + client_y) );
    msg->pt = virt;
}
