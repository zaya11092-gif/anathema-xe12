#!/usr/bin/perl
# SPDX-License-Identifier: MIT
# Passive IORegistry check. Never infer a GPU mapping or GOP cookie from BAR0.
use strict;
use warnings;

sub check {
    my ($tree)=@_;
    my @roots=grep { /^\+-o .*<class IOPCIDevice,/ } split /(?=^\+-o )/m, $tree;
    my @boot=grep { /^  \+-o \.Display_boot  +<class IONDRVFramebuffer,/m } @roots;
    return "unknown boot framebuffer" unless @boot==1;
    my ($pci,$fb)=split /^  \+-o \.Display_boot  +/m, $boot[0], 2;
    $fb =~ s/^  \+-o .*//ms;
    return "different adapter" unless $pci =~ /"vendor-id" = <02100000>/ &&
        $pci =~ /"device-id" = <4c740000>/;
    return "ambiguous adapter" unless 1==grep { /"vendor-id" = <02100000>/ && /"device-id" = <4c740000>/ } @roots;
    return "missing PCI assignments" unless $pci =~ /"assigned-addresses" = <([0-9a-f]+)>/;
    return "bad PCI record" if length($1)%40;
    my $raw=pack("H*",$1);
    my @bar;
    while(length $raw) {
        my ($reg,$hi,$lo,$sh,$sl)=unpack("V5",substr($raw,0,20,""));
        next unless ($reg & 255)==16 && ($reg & 0x1e000000)==0x02000000;
        push @bar,[$hi*4294967296+$lo,$sh*4294967296+$sl];
    }
    return "ambiguous or absent BAR0" unless @bar==1;
    my ($addr,$size)=@{$bar[0]};
    return "bad BAR0" unless $size && $addr && !($size & ($size-1)) && !($addr%$size);
    return "descriptor mismatch" unless $pci =~ /"IODeviceMemory" = .*?"address"=$addr,"length"=$size\}/;
    return "missing buffer size" unless $fb =~ /^    \|   "IOFBMemorySize" = (\d+)$/m;
    my $bytes=$1;
    return "invalid buffer size" unless $bytes && $bytes<=$size;
    return "1002:744c firmware display, BAR0 bytes=$size, framebuffer bytes=$bytes";
}
if (@ARGV && $ARGV[0] eq "--test") {
    my $s=<<'TREE';
+-o display@0  <class IOPCIDevice, test>
  |   "vendor-id" = <02100000>
  |   "device-id" = <4c740000>
  |   "assigned-addresses" = <100003c209000000000000000000000000000010>
  |   "IODeviceMemory" = (({"address"=38654705664,"length"=268435456}))
  +-o .Display_boot  <class IONDRVFramebuffer, test>
    |   "IOFBMemorySize" = 3145728
TREE
    die "positive" unless check($s) eq "1002:744c firmware display, BAR0 bytes=268435456, framebuffer bytes=3145728";
    my $wide=$s;
    $wide =~ s/100003c209000000000000000000000000000010/100003c310000000000000000800000000000000/;
    $wide =~ s/38654705664,"length"=268435456/68719476736,"length"=34359738368/;
    die "relocated 32 GiB" unless check($wide) eq "1002:744c firmware display, BAR0 bytes=34359738368, framebuffer bytes=3145728";
    die "duplicate" unless check($s.$s) eq "unknown boot framebuffer";
    for my $case (["4c74","c013","different adapter"],["3145728","268435457","invalid buffer size"],
                  ["38654705664","0","descriptor mismatch"],["100003c2","180003c2","ambiguous or absent BAR0"],
                  ["IOFBMemorySize","other","missing buffer size"],["100003c2","100003","bad PCI record"],
                  ["00000010>","0000001>","bad PCI record"]) {
        my ($a,$b,$expected)=@$case;
        my $copy=$s;
        $copy =~ s/\Q$a\E/$b/;
        die $expected unless check($copy) eq $expected;
    }
    print "10 checks passed\n";
    exit;
}
open my $io,"-|","/usr/sbin/ioreg","-r","-n","display","-lw0" or die "ioreg unavailable";
my $tree=do {local $/; <$io>};
close $io or die "ioreg failed";
my $result=check($tree);
print "$result\n";
exit($result =~ /^1002:744c / ? 0 : 1);
