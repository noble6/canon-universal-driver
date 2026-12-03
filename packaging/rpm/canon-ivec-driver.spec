%global debug_package %{nil}
%{!?pkgver: %global pkgver 1.9.3}

Name:           canon-ivec-driver
Version:        %{pkgver}
Release:        1
Summary:        Open-source CUPS driver for Canon PIXMA/MAXIFY inkjets (IVEC)
License:        GPL-3.0-or-later
URL:            https://github.com/noble6/canon-universal-driver
AutoReqProv:    no
Requires:       cups
Requires:       cups-filters
Requires:       ghostscript
Requires:       python3
Requires:       libusb1
Recommends:     libnotify
Suggests:       sane-backends
Suggests:       sane-airscan
Suggests:       python3-pyside6

%description
Open-source CUPS driver (rastertocanonivec, cmdtocanonivec, canonivec USB
backend) covering 164 Canon PIXMA/MAXIFY IVEC inkjets, with Wi-Fi socket://
support, maintenance commands, paper-out notifications, guided manual 2-sided
printing, Canon Photo Print, Print Preview and Canon Printer Control Panel.

%install
SRC="%{_sourcedir}"
make -C "$SRC" DESTDIR="%{buildroot}" PREFIX=/usr SERVERBIN=/usr/lib/cups UDEVDIR=/usr/lib/udev SYSCONFDIR=/etc install
install -Dm644 "$SRC/LICENSE" "%{buildroot}/usr/share/licenses/%{name}/LICENSE"

%post
systemd-tmpfiles --create /usr/lib/tmpfiles.d/canon-ivec.conf 2>/dev/null || true
udevadm control --reload-rules 2>/dev/null || true
echo ">> Run 'canonctl setup' (or 'canonctl setup --wifi') to configure your printer."

%files
/usr/lib/cups/filter/rastertocanonivec
/usr/lib/cups/filter/cmdtocanonivec
%attr(0700,root,root) /usr/lib/cups/backend/canonivec
/usr/share/ppd/canon-ivec
/usr/bin/canonctl
/usr/bin/canon-ivec-notify
/usr/bin/canon-ivec-flip
/usr/bin/canon-ivec-print
/usr/bin/canon-photo-print
/usr/bin/canon-control-panel
/usr/bin/canon-print-preview
/usr/share/applications/canon-photo-print.desktop
/usr/share/applications/canon-control-panel.desktop
/usr/share/applications/canon-print-preview.desktop
/usr/share/kio/servicemenus/canon-photo-print.desktop
/usr/share/kio/servicemenus/canon-ivec-print.desktop
/usr/lib/tmpfiles.d/canon-ivec.conf
/usr/lib/udev/rules.d/71-canon-ivec.rules
%config(noreplace) /etc/xdg/autostart/canon-ivec-notify.desktop
/usr/share/doc/canon-ivec-driver
%license /usr/share/licenses/%{name}/LICENSE
