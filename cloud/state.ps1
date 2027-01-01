# What is running, and who carries our parts, on the cloud test machine.
Get-Service LiquidWindows -ErrorAction SilentlyContinue | Format-Table Name, Status
Get-Process dwm, explorer -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.Id), started $($_.StartTime): " + (($_.Modules | Where-Object ModuleName -match '^(OpenGlass|LiquidTaskbar)').ModuleName -join ', ') }
Get-ChildItem 'C:\Program Files\Liquid Windows', 'C:\ProgramData\OpenGlass' -Recurse -ErrorAction SilentlyContinue | Select-Object FullName, Length | Format-Table -AutoSize | Out-String -Width 200
