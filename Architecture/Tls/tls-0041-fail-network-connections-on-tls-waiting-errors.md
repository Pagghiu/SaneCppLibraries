# TLS-0041: Treat TLS errors while waiting as terminal

Status: Accepted

Network.framework can deliver a trust rejection in the waiting state
(observed with error -9808 and an unrelated anchor on macOS). Treating every
wait as connectivity loss hid this failure until the application deadline.

Resolve nw_error_get_error_domain with the other runtime symbols. Map waiting
with a TLS-domain error to the existing failed event. Keep error-free waits
and other domains unchanged. Report the failure on the loop, cancel and
retain the normal native cancellation barrier. Do not retry using another
trust policy, address or TLS provider in SC.

CheckBasicHttpsClient.py exercises a verified response and rejection without
HTTP bytes or an application timeout, including the standalone consumer.
