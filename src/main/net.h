#pragma once
// Wi-Fi and the station's web page.
// wifi.c: own network, home network, stored settings.  web.c: the page and firmware updates.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NET_AP_SSID "FauxHub"

typedef enum { NET_OFF, NET_AP, NET_JOIN, NET_HOME } net_state_t;

typedef struct {
    net_state_t state;
    bool ap;                            // own network is on
    char ssid[33];                      // home network
    char ip[16];                        // address at which to open the page
    char code[9];                       // password of the own network and code for the page
    char err[40];                       // why the connection failed
} net_view_t;

typedef struct { char ssid[33]; int8_t rssi; bool open; } net_scan_t;

// wifi.c
void wifi_start(void);
void wifi_get(net_view_t *v);
void wifi_join(const char *ssid, const char *pass);     // try a new network and remember it
void wifi_forget(void);                                 // forget the home network
int  wifi_scan(net_scan_t *out, int max);               // number of networks, -1 if the radio is busy

// The same as on the main screen, for the web page
typedef struct {
    char title[16], line[32];           // message instead of readings: NO IRON and the like
    bool ok;                            // the iron is connected, the numbers below are real
    bool known;                         // the setpoint has been read
    bool pending, reject;               // the setpoint is being sent, was rejected
    bool f, have_volts;
    int  temp, set, watts, mv;          // the same degrees as on the screen
    char state[16];
} live_t;

// main.c
void iron_live(live_t *l);
void iron_raw(char *out, size_t cap);                    // the iron's latest replies as they are

// web.c
bool web_start(void);
int  web_progress(void);                                // -1 no update, 0-100 percent, 101 restarting
void trial_start(void);                                 // call first thing at startup
int  trial_left(void);                                  // seconds until the new firmware is rolled back, -1 if it is confirmed
