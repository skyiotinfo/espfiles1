# SkyIoT ESP8266 pump controller

This directory is the active PlatformIO firmware target. Older sketches under
`src/` remain available as references but are not compiled.

## Modules

- `main.cpp` — orchestration, button, display, and cloud work queue
- `device_state.*` — relay control, safety checks, and EEPROM persistence
- `schedule_engine.*` — schedule lifecycle and manual-stop blocking
- `supabase_client.*` — Wi-Fi, TLS, authentication, REST, and RPC calls
- `time_service.*` — NTP-backed UTC clock and DS1307 synchronization
- `app_config.h` — pins and operational intervals
- `secrets.h` — local credentials, ignored by Git

## Provisioning

1. Copy `secrets.example.h` to `secrets.h`.
2. Use a unique Supabase device account and strong password for every device.
3. Ensure RLS limits that account to its assigned `device_id`.
4. Verify that both RPC functions check `auth.uid()` ownership, especially if
   either function is declared `SECURITY DEFINER`.
5. Revalidate `tls_cert.h` if the Supabase endpoint or certificate chain
   changes.

Schedules are interpreted as UTC, matching the previous firmware. Apply an
explicit timezone conversion in the app/database if schedules are local time.

## Build

```shell
pio run
```

The motor always boots OFF. A prior ON state is reported as an error and
reconciled with Supabase instead of automatically energizing the relay.
