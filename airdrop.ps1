# Step 6d: receive a file from an iPhone over AirDrop. Adds a virtual adapter and
# two firewall rules for the duration and removes them afterwards. The receiver
# accepts what is sent without asking; read the text it prints first.
& "$PSScriptRoot\probe.ps1" -Boot -Serve -Awdl -AirDrop
