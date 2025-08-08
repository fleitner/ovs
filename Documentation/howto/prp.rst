==============================
PRP (Parallel Redundancy Protocol)
==============================

This document describes how to configure and use PRP (Parallel Redundancy
Protocol) with Open vSwitch userspace datapath.

What is PRP?
============

PRP (Parallel Redundancy Protocol) is defined in IEC 62439-3 and provides
seamless redundancy for Ethernet networks. PRP works by sending identical
frames simultaneously over two separate networks (LAN A and LAN B), allowing
for zero-time recovery from single network failures.

Key features:
- Zero-time recovery from single failures
- No special topology requirements
- Transparent to upper layer protocols
- Supports both DANP (Doubly Attached Node implementing PRP) and RedBox nodes

Prerequisites
=============

* Open vSwitch with userspace datapath
* Optional: DPDK for improved performance

Configuring PRP Ports
======================

1. Enable PRP on a port and set LAN identifier::

     $ ovs-vsctl set port <port> prp_enabled=true prp_lan_id=LAN_A

2. Configure the partner port (for redundant pairs)::

     $ ovs-vsctl set port <port> prp_partner_port=<partner_port_name>

3. Optional: Configure supervision parameters::

     $ ovs-vsctl set port <port> prp_supervision_enabled=true
     $ ovs-vsctl set port <port> prp_supervision_interval=5000  # 5 seconds

4. Optional: Configure duplicate discard table size::

     $ ovs-vsctl set port <port> prp_discard_table_size=1024

Example Configuration
=====================

For a simple PRP setup with two redundant ports::

    # Create bridge
    $ ovs-vsctl add-br br0
    
    # Add first PRP port (LAN A)
    $ ovs-vsctl add-port br0 eth1
    $ ovs-vsctl set port eth1 prp_enabled=true
    $ ovs-vsctl set port eth1 prp_lan_id=LAN_A
    $ ovs-vsctl set port eth1 prp_partner_port=eth2
    
    # Add second PRP port (LAN B)
    $ ovs-vsctl add-port br0 eth2
    $ ovs-vsctl set port eth2 prp_enabled=true
    $ ovs-vsctl set port eth2 prp_lan_id=LAN_B
    $ ovs-vsctl set port eth2 prp_partner_port=eth1
    
    # Enable supervision frames
    $ ovs-vsctl set port eth1 prp_supervision_enabled=true
    $ ovs-vsctl set port eth2 prp_supervision_enabled=true

Flow Rules
==========

PRP processing can also be controlled with OpenFlow rules:

1. Add PRP trailer to outgoing frames::

     $ ovs-ofctl add-flow br0 'in_port=1,actions=add_prp_trailer(LAN_A,1234),output:2'

2. Remove PRP trailer from incoming frames::

     $ ovs-ofctl add-flow br0 'in_port=2,actions=remove_prp_trailer,output:1'

Monitoring
==========

View PRP statistics::

    $ ovs-vsctl get port <port> prp_statistics

Available statistics include:
- frames_sent: Total frames transmitted with PRP trailers
- frames_received: Total PRP frames received
- duplicates_discarded: Number of duplicate frames discarded
- supervision_frames_sent: Supervision frames transmitted
- supervision_frames_received: Supervision frames received
- prp_frames_processed: Total PRP frames processed
- errors: Processing errors

Performance Considerations
==========================

* DPDK backend provides better performance for high packet rates
* Duplicate discard table size affects memory usage and lookup performance
* Supervision frame interval affects network overhead

Troubleshooting
===============

1. Verify PRP is enabled::

     $ ovs-vsctl get port <port> prp_enabled

2. Check LAN ID configuration::

     $ ovs-vsctl get port <port> prp_lan_id

3. Monitor error statistics::

     $ ovs-vsctl get port <port> prp_statistics

4. Check OpenFlow rules::

     $ ovs-ofctl dump-flows <bridge>

Limitations
===========

* PRP is only supported with userspace datapath
* Requires sufficient packet buffer space for trailer addition
* Maximum frame size is limited by interface MTU minus PRP trailer size (6 bytes)

References
==========

* IEC 62439-3: Industrial communication networks - High availability automation
  networks - Part 3: Parallel Redundancy Protocol (PRP) and High-availability
  Seamless Redundancy (HSR)
