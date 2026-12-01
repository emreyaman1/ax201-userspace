# Step 6e: send a small generated test picture to an iPhone over AirDrop. Adds a
# virtual adapter and two firewall rules for the duration and removes them
# afterwards. It advertises over Bluetooth to wake receivers visible to everyone.
& "$PSScriptRoot\probe.ps1" -Boot -Serve -Awdl -AirDrop -Send
