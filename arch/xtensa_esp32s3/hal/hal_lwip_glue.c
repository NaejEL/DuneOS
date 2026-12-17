/*
 * ESP-IDF's lwIP port registers the range of socket fds with esp_vfs from its
 * sys_init(), with an ESP_ERROR_CHECK: a full esp_vfs table aborted the first
 * WiFi bring-up (the VFS-slot lesson of CLAUDE.md). Sockets are native fds since
 * VFS-NATIVE-01 S3 (ADR 062), numbered by the native table and reached through
 * the socket backend, so the registration has nothing to serve. arch.cmake links
 * every reference to it to this empty function; no esp_vfs slot is taken and
 * nothing can abort.
 *
 * What this costs: no ESP-IDF component may call read/write/close on a socket
 * through libc and expect lwIP to answer. None does (DuneOS reaches lwIP through
 * the socket backend alone).
 */

void __wrap_esp_vfs_lwip_sockets_register(void)
{
}
