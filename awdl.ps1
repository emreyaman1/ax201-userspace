# Step 6c: serve the card to winawdl's AWDL daemon (awdld) and watch it find the
# iPhone. Needs awdld built by scripts\build-awdld.ps1.
& "$PSScriptRoot\probe.ps1" -Boot -Serve -Awdl
