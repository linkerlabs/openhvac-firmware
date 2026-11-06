<#
.SYNOPSIS
    Convenience wrapper invoking build.py
#>
param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Args
)

& python "$PSScriptRoot\..\build.py" @Args
exit $LASTEXITCODE
