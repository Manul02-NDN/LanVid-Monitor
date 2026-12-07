# Gate M5.2 — Windows Defender Firewall Rule Provisioning for LanVid Studio (ULLC v12.2 & LVSP)
# Opens inbound UDP pool 51220-51235 (up to 16 concurrent ULLC v12.2 cameras),
# LVSP Multi-Cam audio/video (:5006), Duplex Tally/Intercom (:5022-5024),
# mDNS/NSD & Camera Discovery (:5001, :5028, :5099, :5353), and LVSP Control TCP (:5029-5045).

$ErrorActionPreference = "Stop"

$udpRuleName = "LanVid Studio ULLC & LVSP Inbound UDP"
$tcpRuleName = "LanVid Studio LVSP Control Inbound TCP"

Get-NetFirewallRule -DisplayName $udpRuleName -ErrorAction SilentlyContinue | Remove-NetFirewallRule
Get-NetFirewallRule -DisplayName $tcpRuleName -ErrorAction SilentlyContinue | Remove-NetFirewallRule

New-NetFirewallRule `
    -DisplayName $udpRuleName `
    -Direction Inbound `
    -Action Allow `
    -Protocol UDP `
    -LocalPort @("51220-51235", "5001", "5006", "5022-5024", "5028", "5099", "5353") `
    -Profile Private,Domain,Public `
    -Description "Allows inbound ULLC v12.2 video datagrams (51220-51235), LVSP 48 kHz audio (:5006), Intercom (:5022), and mDNS discovery." | Out-Null

New-NetFirewallRule `
    -DisplayName $tcpRuleName `
    -Direction Inbound `
    -Action Allow `
    -Protocol TCP `
    -LocalPort @("5029-5045") `
    -Profile Private,Domain,Public `
    -Description "Allows LVSP TCP control signaling for LanVid Studio." | Out-Null

Write-Host "[OK] Registered Windows Firewall rules: '$udpRuleName' (UDP 51220-51235, 5006, 5022-5024, 5028, 5353) and '$tcpRuleName'."
