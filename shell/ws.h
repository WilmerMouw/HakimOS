/* Minimal WebSocket client: text frames only, trusted local peer. */
#pragma once
int  ws_connect(const char *host, int port);      /* 1 on success */
int  ws_connected(void);
void ws_close(void);                              /* drop the socket (a dead cable leaves it half-open) */
void ws_send(const char *text);                   /* text < 64 KiB */
int  ws_poll(char *out, int cap);                 /* 1 if a message was written to out */
