#!/usr/bin/perl
# SPDX-License-Identifier: MIT
# Read only the XTX's published IORegistry properties. No files, service opens,
# PCI configuration access, memory maps, register reads or hardware tests.
use strict;
use warnings;
use Config;

my %identity = (
    'vendor-id' => 0x1002, 'device-id' => 0x744c, 'revision-id' => 0xc8,
    'subsystem-vendor-id' => 0x1eae, 'subsystem-id' => 0x7901, 'class-code' => 0x030000,
);
my %include = map { $_ => 1 } (keys %identity, 'reg', 'assigned-addresses', 'AAPL,boot-display', 'iommu-parent');

sub invalid {
    print "result=inconclusive reason=$_[0]\n";
    exit 2;
}

# ioreg -r emits a new root for each match. Never inherit fields from a
# parent, child, other card or a dictionary embedded in a property value.
sub collect {
    my ($fh) = @_;
    my ($node, $inside, @nodes);
    while (my $line = <$fh>) {
        if ($line =~ /^[ |\t]*\+-o\s/) {
            invalid('truncated-block') if $inside;
            undef $node;
            if ($line =~ /^\+-o\s.*?<class IOPCIDevice[,>]/) {
                $node = {};
                push @nodes, $node;
            }
            next;
        }
        next unless $node;
        if ($line =~ /^[ |\t]*\{\s*$/) {
            invalid('unexpected-block') if $inside || keys %$node;
            $inside = 1;
            next;
        }
        if ($line =~ /^[ |\t]*\}\s*$/) {
            invalid('unexpected-end') unless $inside;
            $inside = 0;
            undef $node;
            next;
        }
        next unless $line =~ /^[ |\t]*"([^"]+)"\s*=\s*(.*?)\s*$/;
        my ($key, $value) = ($1, $2);
        # Only handle single-line property values. Never promote nested keys.
        invalid('multiline-property') if ($value =~ /^\{/ && $value !~ /\}$/) ||
                                          ($value =~ /^\(/ && $value !~ /\)$/);
        next unless $include{$key};
        # Retain presence only for hints. All numeric evidence must be OSData.
        my $hint = $key eq 'AAPL,boot-display' || $key eq 'iommu-parent';
        my $hex = !$hint && $value =~ /^<([0-9a-fA-F]+)>$/ ? lc($1) : '';
        push @{$node->{$key}}, $hex;
    }
    invalid('input-read') unless eof($fh);
    invalid('truncated-block') if $inside;
    return @nodes;
}

sub match_board {
    my @found;
    for my $node (@_) {
        # A repeated target property is ambiguous even if both values agree.
        my @vendors = @{$node->{'vendor-id'} // []};
        my @devices = @{$node->{'device-id'} // []};
        next unless grep { $_ eq '4c740000' } @devices;
        next if @vendors == 1 && $vendors[0] =~ /^[a-f0-9]{8}$/ && $vendors[0] ne '02100000';
        push @found, $node;
    }
    invalid('no-target') unless @found;
    invalid('multiple-targets') unless @found == 1;
    my $p = $found[0];
    for my $key (sort keys %$p) {
        invalid("duplicate-$key") unless @{$p->{$key}} == 1;
        $p->{$key} = $p->{$key}[0];
    }
    for my $key (sort keys %identity) {
        invalid("unexpected-$key") unless defined($p->{$key}) &&
            $p->{$key} eq unpack('H*', pack('V', $identity{$key}));
    }
    return $p;
}

sub tuples {
    my ($p, $key) = @_;
    my $hex = $p->{$key};
    invalid("missing-$key") unless defined $hex;
    invalid("invalid-$key") unless length($hex) && length($hex) % 40 == 0;
    # Five little-endian 32-bit cells. High address/length cells come first.
    return map { [unpack('V5', pack('H*', $_))] } ($hex =~ /(.{40})/g);
}

sub inspect {
    my ($p) = @_;
    my @reg = tuples($p, 'reg');
    my $bdf = $reg[0][0];
    invalid('reg-config-or-function') if $bdf & 0xff0007ff;
    for my $entry (@reg) {
        invalid('reg-bdf') if ($entry->[0] ^ $bdf) & 0x00ffff00;
    }
    my (%bar, %seen);
    for my $row (tuples($p, 'assigned-addresses')) {
        my ($tag, $ah, $al, $sh, $sl) = @$row;
        my $key = $tag & 0xff;
        invalid('assignment-bdf') if ($tag ^ $bdf) & 0x00ffff00;
        invalid('duplicate-register') if $seen{$key}++;
        # The XTX's BAR0 and BAR2 occupy two slots apiece. BAR4 can be I/O.
        invalid('upper-half-assigned') if $key == 0x14 || $key == 0x1c;
        next if $key == 0x20 && ($tag & 0x03000000) == 0x01000000;
        next unless $key == 0x10 || $key == 0x18 || $key == 0x20 || $key == 0x24;
        my $number = ($key - 0x10) >> 2;
        # Registry fixtures use both memory space codes 2 and 3. Neither
        # proves the hardware BAR type or whether PCI memory decode is on.
        invalid("bar$number-space") if !($tag & 0x02000000) || ($tag & 0x1c000000);
        my $base = ($ah << 32) | $al;
        my $size = ($sh << 32) | $sl;
        invalid("bar$number-size") if !$size || ($size & ($size - 1));
        invalid("bar$number-base") if !$base || ($base & ($size - 1));
        # An aligned power-of-two interval can end at UINT64_MAX. Do not add 1.
        my $last = $base | ($size - 1);
        for my $other (values %bar) {
            invalid('overlapping-ranges') if $base <= $other->{last} && $other->{base} <= $last;
        }
        $bar{$number} = {base => $base, size => $size, last => $last, tag => $tag};
    }
    invalid('missing-bar0') unless $bar{0};
    invalid('missing-bar5') unless $bar{5};

    printf "pci=1002:744c revision=c8 subsystem=1eae:7901 class=030000 bdf=%02x:%02x.0\n",
        ($bdf >> 16) & 255, ($bdf >> 11) & 31;
    for my $n (0, 2, 4, 5) {
        next if $n == 4 && !exists $bar{4};
        my $b = $bar{$n};
        if (!$b) { print "BAR$n=unreported\n"; next; }
        printf "BAR%d base=0x%016x last=0x%016x bytes=%u tag=0x%08x\n",
            $n, @$b{qw(base last size tag)};
    }
    for my $key ('AAPL,boot-display', 'iommu-parent') {
        print "$key=", (exists $p->{$key} ? 'present' : 'absent'), " ";
    }
    print "(property presence only)\n";
    my $exact = $bar{0}{size} == (32 << 30);
    my $fits = $bar{0}{size} >= (24576 << 20) - 65536 + 10240;
    my $status = $bar{5}{size} >= (0x16061 + 1) * 4;
    printf "BAR0_exact_32GiB=%s discovery_offsets=%s BAR5_status_offsets=%s\n",
        $exact ? 'yes' : 'no', $fits ? 'fit' : 'outside', $status ? 'fit' : 'outside';
    print "scope=published-ranges-only decode=unknown discovery_read=untested DMA=untested\n";
    if (!$exact || !$status) {
        print "result=outside-trial-criteria\n";
        return 1;
    }
    print "result=published-32GiB\n";
    return 0;
}

if (@ARGV != 1 || ($ARGV[0] ne '--stdin' && $ARGV[0] ne '--macos')) {
    print "Usage: /usr/bin/perl xtx-bar32.pl --macos | --stdin\n";
    exit(@ARGV == 1 && $ARGV[0] eq '--help' ? 0 : 64);
}
invalid('requires-64-bit-perl') if $Config{uvsize} < 8;
my @nodes;
if ($ARGV[0] eq '--stdin') {
    print "source=stdin (unverified input)\n";
    @nodes = collect(\*STDIN);
} else {
    invalid('requires-Darwin') unless $^O eq 'darwin';
    local %ENV = (PATH => '/usr/bin:/bin:/usr/sbin:/sbin', LC_ALL => 'C');
    print "source=macOS-IORegistry sampled_utc=", scalar(gmtime), "\n";
    open my $io, '-|', '/usr/sbin/ioreg', '-r', '-c', 'IOPCIDevice', '-d', '1', '-l', '-w0'
        or invalid('ioreg-unavailable');
    @nodes = collect($io);
    close $io or invalid('ioreg-failed');
}
exit inspect(match_board(@nodes));
