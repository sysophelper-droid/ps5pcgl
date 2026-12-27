# Reporting with a QR code

[Polska wersja](../ISSUE_REPORTING.md)

## Opening a report

- In the game details, select **Report a problem** or **Works**. The second option opens the same compatibility form with **Works** selected.
- To report a launcher problem, select **Help → Report a problem**.
- Scan the code with your phone and open the GitHub link. For a game problem, choose **Does not work** if the game fails to start at all. Fill in the description, review the data and submit the form on your phone.

## Data in the form

The launcher generates the code locally and sends nothing. Your phone passes the prefilled fields to GitHub when you open the link. The issue becomes public when you submit the form.
Prefill on your phone requires the issue templates to be on the GitHub repository's default branch.

| Field | What the launcher fills in |
|---|---|
| App and runtime | The launcher version and build ID and the selected runtime version, when known. |
| Console | The model, if the last recovered session supplied it, and the system software version the launcher reads (since 1.4.5, e.g. "PS5 Pro, 13.60"). A part that cannot be read is left out — never guessed. You can add other details. |
| Game | Store, storage type (USB, internal storage or M.2) and result. The code in Help opens the launcher form without game fields. |
| Profile | Graphics, display, input and runtime settings. The code includes the number of environment overrides, selected known flags such as disabled game fixes, and whether custom Wine channels are present. |
| Codes | Available fixed stage, error and outcome codes from the last attempt. If access to `/data` failed, the form also includes the Lapy stage and errno, e.g. `lapy=201 errno=54`, even before a game launch. Log text stays out of the report. |

**Include the game name** is off each time you open the screen. You can include the public catalog title, and the QR code updates immediately. Enter unmatched local game names and custom aliases by hand. With the toggle off, the issue title is generic and the game field is blank.

When the URL exceeds the QR limit, the launcher first uses a generic issue title. If the URL is still too long, it replaces the profile with a note asking you to add the settings by hand. Finally it omits the console model and system software version. For `/data` access failures it retains the system version when known. The form keeps the available storage type and fixed codes, along with the game name in its own field if you chose to include it.

Before you submit, remove account information, tokens, sign-in codes, IP addresses and private paths from descriptions, logs and screenshots.

## Reporting without a QR code

Open the [issue forms](https://github.com/sysophelper-droid/ps5pcgl/issues/new/choose) and fill in the fields yourself.
