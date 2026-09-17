#pragma once

// Copy this file to secrets.h and provision unique credentials for each device.
// Never commit secrets.h.
namespace Secrets {
constexpr char WIFI_SSID[] = "your-wifi-ssid";
constexpr char WIFI_PASSWORD[] = "your-wifi-password";
constexpr char SUPABASE_URL[] = "https://your-project.supabase.co";
constexpr char SUPABASE_ANON_KEY[] = "your-anon-key";
constexpr char DEVICE_EMAIL[] = "device-1001@example.com";
constexpr char DEVICE_PASSWORD[] = "use-a-unique-strong-password";
}  // namespace Secrets
