; // messages.mc - Event Log message table for WinSvcTemplate.
; //
; // mc.exe compiles this into:
; //   messages.h    - MSG_* constants used with ReportEventW
; //   messages.rc   - resource script embedding the table into winsvc.exe
; //   MSG00409.bin  - the binary message table (English)
; //
; // Event Viewer shows the low 16 bits of the ID. We keep Severity=Success
; // and no facility so the shown "Event ID" equals the MessageId below.
; // The event *level* (Information/Warning/Error) comes from ReportEventW's wType.
; //
; // Never renumber existing messages: admins filter and alert on these IDs.

MessageIdTypedef=DWORD

SeverityNames=(Success=0x0:STATUS_SEVERITY_SUCCESS
               Informational=0x1:STATUS_SEVERITY_INFORMATIONAL
               Warning=0x2:STATUS_SEVERITY_WARNING
               Error=0x3:STATUS_SEVERITY_ERROR)

LanguageNames=(English=0x409:MSG00409)

MessageId=1
Severity=Success
SymbolicName=MSG_GENERIC
Language=English
%1
.

MessageId=100
Severity=Success
SymbolicName=MSG_SERVICE_STARTED
Language=English
The service started (version %1).
.

MessageId=101
Severity=Success
SymbolicName=MSG_SERVICE_STOPPED
Language=English
The service stopped. Reason: %1.
.

MessageId=102
Severity=Success
SymbolicName=MSG_SERVICE_FAILED
Language=English
The service failed: %1
.

MessageId=110
Severity=Success
SymbolicName=MSG_PRESHUTDOWN
Language=English
Preshutdown notification received. Stopping within %1 ms.
.

MessageId=111
Severity=Success
SymbolicName=MSG_SHUTDOWN
Language=English
Shutdown notification received.
.

MessageId=120
Severity=Success
SymbolicName=MSG_POWER_EVENT
Language=English
Power event: %1.
.

MessageId=121
Severity=Success
SymbolicName=MSG_SESSION_CHANGE
Language=English
Session change: %1 (session %2).
.
