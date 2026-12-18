/* no bsd ptys in this kernel. ptmx or bust */
#define USE_DEV_PTMX 1
/* Six logins at once used up the memory and the board stood still. A connection
 * that does not log in must not keep its place for the default of 5 minutes. */
#define INETD_MAX_SESSIONS 4
#define INETD_SESSION_LOCK "/run/ssh-session."
#define AUTH_TIMEOUT 120
