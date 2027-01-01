#!/usr/bin/perl
# SPDX-License-Identifier: MIT
# Read two registry planes in one boot. Only print controller diagnostics.
use strict;
use warnings;

sub snapshot {
    my ($fh, $power) = @_;
    my (%nodes, @stack, $node);
    while (<$fh>) {
        if (/^([ |]*)\+-o .*?<class ([^,]+), id (0x[0-9a-f]+)/i) {
            my ($level,$class,$id) = (length($1),$2,$3);
            pop @stack while @stack && $stack[-1]{level} >= $level;
            my $parent = @stack ? $stack[-1]{id} : '';
            $parent = $nodes{$parent}{parent}
                if $power && $parent && $nodes{$parent}{class} eq 'IOPowerConnection';
            $node = {level=>$level, class=>$class, id=>$id, parent=>$parent};
            push @stack,$node;
            $nodes{$id}=$node;
            next;
        }
        next if $power || !$node;
        if (/"(vendor-id|device-id|class-code|reg)" = <([a-f0-9]{8})[a-f0-9]*>/i) {
            $node->{$1}=unpack('V',pack('H*',$2));
        } elsif (/"IOPowerManagement" = \{/) {
            while (/"(CurrentPowerState|MaxPowerState|ChildProxyPowerState)"=(\d+)/g) {
                $node->{$1}=$2;
            }
        } elsif (/"controller-statistics" = \{/) {
            $node->{io}=$1 if /"kControllerStatIOCount"=(\d+)(?=[,}])/;
            while (/"kPowerState(On|Off|Suspended)"="(\d+)ms \(\d+%\)"/g) {
                $node->{lc $1}=$2;
            }
        } elsif (/"anathema-usb-map-ports" = (\d+)/) {
            $node->{map}=$1;
        }
    }
    return \%nodes;
}

sub state {
    my ($n)=@_;
    return ($n->{CurrentPowerState}//'?').'/'.($n->{MaxPowerState}//'?');
}

# Port ranges in a decision are sorted and coalesced by xboot's fmt_ports.
# High xHCI port numbers may be assigned low device-tree locations.
sub port_list {
    my ($text)=@_;
    my @ports;
    for (split /,/,$text,-1) {
        return unless /^([1-9][0-9]{0,2})(?:-([1-9][0-9]{0,2}))?$/;
        my ($lo,$hi)=(0+$1,0+($2//$1));
        return if $hi>255 || (defined $2 && $hi<=$lo) || (@ports && $lo<=$ports[-1]+1);
        push @ports,$lo..$hi;
    }
    return @ports;
}

# Require the decision and the final per-port map for the same controller.
# The map is a loader observation only. Never echo names or override text.
sub loader_kept {
    return if @_ < 3;
    my ($header,@rest)=@_;
    return unless $header =~ /^MaxPorts ([1-9][0-9]{0,2}), protocols \[([^\]]+)\]$/;
    my ($max,$ranges)=($1,$2);
    return if $max>255;
    my %ports;
    for (split /, /,$ranges,-1) {
        return unless /^usb([23]) ([1-9][0-9]{0,2})\+([1-9][0-9]{0,2})$/;
        my ($kind,$lo,$hi)=($1,$2,$2+$3-1);
        return if $hi>$max;
        for my $p ($lo..$hi) {
            return if exists $ports{$p};
            $ports{$p}=$kind;
        }
    }
    my $map=pop @rest;
    my $decision=pop @rest;
    return unless $decision =~ /^keeping ([1-9][0-9]{0,2}) of ([1-9][0-9]{0,2}) ports: ([0-9,-]+)$/;
    my ($n,$total,$list)=($1,$2,$3);
    my @kept=port_list($list);
    return unless @kept==$n && $total==keys %ports;
    my (%override,%type,%dropped);
    for (@rest) {
        if (/^override from usbmap\.txt: ([0-9,-]+)(?: ([0-9=,]*))?$/ && !%override && !%dropped) {
            my ($numbers,$typed)=($1,$2//'');
            %override=map { $_=>1 } port_list($numbers);
            return unless %override;
            for (split /,/,$typed,-1) {
                return unless /^([1-9][0-9]{0,2})=(0|[1-9][0-9]{0,2})$/ &&
                    $override{$1} && $2<=255 && !exists $type{$1};
                $type{$1}=$2;
            }
        } elsif (/^port ([1-9][0-9]{0,2}) dropped: / && $ports{$1} && !$dropped{$1}++) {
            next;
        } else {
            return;
        }
    }
    # Automatic selection never drops a port when all fit. An override
    # can exceed 15 entries, or specify a connector for an unchanged list.
    return if !%override && ($n>15 || ($total<=15 && $n<$total));
    return if $n==$total && $kept[-1]<=15 && !%type;
    return unless $n+keys(%dropped)==$total;
    return unless $map =~ /^map: (.+)$/;
    my @rows=split /, /,$1,-1;
    return unless @rows==$n;
    for my $p (@kept) {
        return unless $ports{$p} && !$dropped{$p};
        my $row=shift @rows;
        return unless $row =~ /^$p usb$ports{$p} (?:-|[A-Z0-9_]{4})(?: type (0|[1-9][0-9]{0,2}))?$/;
        return if defined $1 && $1>255;
        return if exists $type{$p} && (!defined $1 || $1!=$type{$p});
    }
    # Overrides can also name ports absent from the advertised ranges.
    if (%override) {
        for my $p (keys %ports) {
            return if $override{$p} && $dropped{$p};
            return if !$override{$p} && !$dropped{$p};
        }
    }
    return $list;
}

sub boot_maps {
    my ($fh)=@_;
    my (%maps,%selection);
    my ($skipped,$boots)=(0,0);
    while (<$fh>) {
        $boots++ if /^anathema-xboot boot log\r?$/;
        $skipped=1 if /^usb map: (?:skipped by marker|no MCFG, skipped)/;
        if (/usb handoff: usb ([0-9a-f]{2}:[0-9a-f]{2}\.[0-7]) 1b21:(242[56]): (.*)/i) {
            my ($key,$msg)=(lc("$1/$2"),$3);
            $maps{$key}='left-alone' if $msg =~ /^prog-if 0x40, left alone/;
            $maps{$key}='released' if $msg =~ /^firmware released ownership after /;
            $maps{$key}='forced-clear' if $msg =~ /^firmware kept ownership for \d+ ms, forced bios-owned clear/;
            if ($msg =~ /^after: legacy support 0x([0-9a-f]{8}) /i) {
                my $bits=hex $1;
                my ($result)=split / /,($maps{$key}//'unknown');
                $maps{$key}=$result.($bits==0xffffffff ? ' ownership=unreadable' :
                    sprintf(' bios-owned=%d os-owned=%d',($bits>>16)&1,($bits>>24)&1));
            }
            next;
        }
        next unless /usb map ([0-9a-f]{2}:[0-9a-f]{2}\.[0-7]): (.*)/i;
        my ($bdf,$msg)=(lc $1,$2);
        my $exact=$-[0]==0;
        $msg =~ s/\r$//;
        if ($msg =~ /^(?:MaxPorts|no usable bar0|no change|override|port |keeping|map:)/i) {
            push @{$selection{$bdf}},$exact ? $msg : '';
        } elsif ($msg =~ /^ports in use:/ && @{$selection{$bdf}//[]}>1) {
            push @{$selection{$bdf}},'';
        }
        if ($msg =~ /^no usable bar0 /i) {
            $maps{$bdf}='bar0-unavailable';
        } elsif ($msg =~ /^MaxPorts (\d+), protocols \[([^\]]*)\]/) {
            my ($max,$ranges)=($1,$2);
            my $count=()=$ranges =~ /usb\d+ \d+\+\d+/g;
            $maps{$bdf}="max-ports=$max protocols=$count";
        } elsif (exists $maps{$bdf} && $msg =~ /^ports in use: (none|[0-9,-]+)\s*$/) {
            $maps{$bdf}.=" in-use=$1";
        }
    }
    unless ($skipped || $boots>1) {
        for my $bdf (keys %selection) {
            my $kept=loader_kept(@{$selection{$bdf}});
            $maps{$bdf}.=" loader-kept=$kept" if defined $kept;
        }
    }
    return \%maps;
}

sub report {
    my ($service,$power,$boot)=@_;
    my @lines;
    for my $id (sort keys %$service) {
        my $pci=$service->{$id};
        next unless $pci->{class} eq 'IOPCIDevice' && ($pci->{'vendor-id'}//0)==0x1b21;
        my $dev=$pci->{'device-id'}//0;
        my $cc=$pci->{'class-code'}//0;
        my $xhci=$dev==0x2426 && $cc==0x0c0330;
        next unless $xhci || ($dev==0x2425 && $cc==0x0c0340);
        my $reg=$pci->{reg};
        my $bdf=defined $reg ? sprintf('%02x:%02x.%x',($reg>>16)&255,($reg>>11)&31,($reg>>8)&7) : '?';
        my @kids=grep { $_->{parent} eq $id } values %$service;
        my $line=sprintf('%s 1b21:%04x %s pci-power=%s proxy=%s in-power-plane=%s children=%d',
            $bdf,$dev,$xhci?'xHCI':'USB4',state($pci),$pci->{ChildProxyPowerState}//'?',
            exists $power->{$id}?'yes':'no',scalar @kids);
        if ($boot) {
            my $key=sprintf('%s/%04x',$bdf,$dev);
            $line.=' handoff='.($boot->{$key}//'unknown');
        }
        if ($xhci) {
            $line.=' loader='.($boot->{$bdf}//'unknown') if $boot;
            $line.=' mapped-ports='.($pci->{map}//'unreported');
            my @drivers=grep { $_->{class}=~/^Apple(?:ASMediaUSBXHCI|USBXHCIPCI)$/ } @kids;
            $line.=' apple-xhci=absent' unless @drivers;
            for my $driver (@drivers) {
                my $did=$driver->{id};
                my $edge=!exists $power->{$did} ? 'missing' :
                    $power->{$did}{parent} eq $id ? 'matched' : 'different';
                my @ports=grep { $_->{parent} eq $did && $_->{class}=~/^AppleUSB\d+XHCIPort$/ } values %$service;
                my @linked=grep { exists $power->{$_->{id}} && $power->{$_->{id}}{parent} eq $did } @ports;
                $line.=sprintf(' driver-power=%s power-parent=%s root-ports=%d linked-ports=%d',
                              state($driver),$edge,scalar @ports,scalar @linked);
                $line.=' io-count='.($driver->{io}//'?');
                for my $state (qw(on off suspended)) {
                    $line.=" $state-ms=".($driver->{$state}//'?');
                }
                if ($boot && ($boot->{$bdf}//'') =~ /^max-ports=(\d+) protocols=(\d+)/) {
                    my ($max,$protocols)=($1,$2);
                    $line.=' observation=loader-ports-only' if $max && $max<255 && $protocols && !@ports;
                }
            }
        }
        push @lines,$line;
    }
    return @lines;
}

unless (caller) {
    die "Usage: perl usb4_power.pl [boot.log]\n" if @ARGV>1;
    my $boot;
    if (@ARGV) {
        open my $file,'<',$ARGV[0] or die "Cannot open boot log: $!";
        $boot=boot_maps($file);
        close $file;
    }
    open my $s,'-|','/usr/sbin/ioreg','-p','IOService','-l','-w0' or die "IOService: $!";
    my $service=snapshot($s,0);
    close $s or die "Cannot read IOService\n";
    open my $p,'-|','/usr/sbin/ioreg','-p','IOPower','-w0' or die "IOPower: $!";
    my $power=snapshot($p,1);
    close $p or die "Cannot read IOPower\n";
    my @lines=report($service,$power,$boot);
    die "No matching ASMedia PCI functions found\n" unless @lines;
    print "$_\n" for @lines;
}
1;
