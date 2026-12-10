# 1. Installing and updating

The firmware is a single file named `app`. The module keeps its running
firmware on its internal boot card; installing copies a file from the
front-panel microSD card to the boot card.

Your folders, presets and samples need no conversion. A8M reads stock
presets as they are (see [Compatibility](13-compatibility.md)).

## Installing from stock firmware

1. Copy `app` to the root of the front microSD card.
2. Insert the card, then choose UTILITY > LOAD SOFTWARE and follow the
   screen, as described in the Assimil8or manual.
3. Restart the module when the stock firmware asks you to.

Stock's Load Software installs only the file named exactly `app`.

## LOAD SOFTWARE in A8M

Once A8M is installed, updates and changes of firmware go through its own
LOAD SOFTWARE page (UTILITY > LOAD SOFTWARE). It lists every firmware file
on the root of the front card, tells you what each one is, and installs the
one you pick.

![LOAD SOFTWARE with an A8M build selected](img/01-load-software.png)

**File list.** The page lists the files named `app` or `app.` followed by
anything (`app.new`, `app.og`, `app.stock`), in natural name order,
up to 32 files. FILE shows the position in the list, such as 1/2. Turn
DATA 1 to step through them.

**What the file is.** Under the name, A8M identifies the file:

- **A8M** and its version. A development build shows a second line with
  its build tag.
- **A8M (OLDER BUILD)** for an A8M build from before builds carried a
  version.
- **STOCK 3.04**, **STOCK 3.02** or **STOCK 3.00** for Rossum's releases.
- **UNKNOWN APP**, in yellow, for anything else. It can still be
  installed.

Below that come the file's size in bytes and two warnings when they apply:
**SAME AS RUNNING** (the file is the version already installed) and
**n UNSAVED PRESETS** (installing restarts the module, and unsaved edits
are lost). RUNNING, at the bottom, is the version installed now.

![LOAD SOFTWARE with a stock file selected](img/01-load-software-stock.png)

**Refused files.** A file that cannot be a valid firmware is shown in red
with the reason, and BOOT CARD UNCHANGED: APP TOO SHORT, APP TOO BIG
(over 16 MB), BAD HEADER, or DAMAGED A8M APP (an A8M file whose built-in
check fails, such as a partial copy).

### Installing a file

1. Turn DATA 1 to the file and click DATA 1.
2. INSTALL APP? asks for confirmation. Choose INSTALL (or CANCEL).
3. The page shows WRITING BOOT CARD, then VERIFYING, with a progress bar.
   Any button cancels during these two steps, and the boot card is left as
   it was.
4. INSTALLED appears, then RESTARTING..., and the module restarts by itself
   about a second later. If it does not, the page says POWER CYCLE: turn
   the module off and on.

The new file is written to the boot card under a temporary name, read back
and checked, and only then swapped in. The previous firmware stays on the
boot card as `app.bak`. Nothing is written to the front card.

**Note:** installing from A8M is slower than from stock firmware. It writes
the boot card one block at a time.

If no file is found, the page says NO APP ON CARD and PUT APP OR APP.* IN
THE CARD'S ROOT. Click DATA 1 to look again after inserting a card.

## Going back to stock

Put Rossum's `app` on the front card under another name (`app.og`, say)
and install it from A8M's LOAD SOFTWARE like any other file. A8M
recognises it as STOCK 3.0x.

To come back to A8M later, use the stock firmware's Load Software, which
only installs the file named `app`. Keep an A8M build on the card under
that name.

## If the firmware file is damaged

Every A8M build carries a checksum of itself. At power-on the firmware
checks it, and if it fails, the screen says IMAGE DAMAGED and lists the
bad parts, and goes no further. The `app` on the module's boot card needs
replacing with a good copy.

LOAD SOFTWARE runs the same check on an A8M file before installing it
(DAMAGED A8M APP), so a partial copy on the front card is refused rather
than installed.
