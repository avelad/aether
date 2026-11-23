#include "svc_netscan.h"

const netscan_port_spec_t netscan_common_ports[NETSCAN_PORT_MAX] = {
    {21, "FTP"},
    {22, "SSH / SFTP"},
    {23, "Telnet"},
    {53, "DNS"},
    {80, "HTTP"},
    {443, "HTTPS"},
    {445, "SMB"},
    {587, "SMTP"},
    {631, "IPP"},
    {990, "FTPS"},
    {1194, "OpenVPN"},
    {1723, "PPTP"},
    {1883, "MQTT"},
    {3389, "RDP"},
    {5900, "VNC"},
    {8080, "HTTP"},
    {8096, "Jellyfin/Emby"},
    {8123, "Home Assistant"},
    {8920, "Jellyfin/Emby"},
    {32400, "Plex"},
};

const char *netscan_port_service(uint16_t port)
{
    for (unsigned i = 0; i < NETSCAN_PORT_MAX; ++i) {
        if (netscan_common_ports[i].port == port) {
            return netscan_common_ports[i].service;
        }
    }
    return "—";
}
