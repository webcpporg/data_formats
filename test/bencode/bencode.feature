Feature: Canonical Bencode and borrowed input

  @B01
  Scenario: Four wire kinds
    Given a list containing an integer, a byte string and an empty list
    When the application inspects the elements
    Then only the integer reports is_integer() as true

  @B02
  Scenario: Exact signed integers
    Given the integer i18446744073709551616e
    When a reader attempts conversion to uint64_t
    Then conversion fails and the exact decimal spelling remains accessible

  @B03
  Scenario: Octet strings
    Given a record contains an embedded zero
    When a consumer encodes and decodes the record
    Then all bytes and the original payload size are preserved

  @B04
  Scenario: Dictionary order
    Given a dictionary repeats a key or decreases in byte order
    When a caller requests strict navigation or length inspection
    Then the operation rejects the dictionary

  @B05
  Scenario: Length inspection
    Given the input 03:abc
    When the caller selects inspection
    Then the view retains the input and marks the value noncanonical

  @B06
  Scenario: Frame boundaries
    Given the input leX
    When the typed parser reads one frame
    Then two bytes are consumed and a complete parse would reject the suffix

  @B07
  Scenario: Partial input
    Given a prefix containing one of three promised payload bytes
    When empty nonfinal and final writes follow
    Then only the final write reports an incomplete string

  @B08
  Scenario: Terminal failure
    Given an explicit failure has been set
    When the caller writes a valid frame before and after reset
    Then the first write consumes nothing and the second completes

  @B09
  Scenario: Original intervals
    Given the input d4:infod4:name1:xee
    When the caller selects info
    Then the interval [7,18) contains d4:name1:xe

  @B10
  Scenario: Caller storage
    Given a tracked resource and an immutable input
    When the caller moves and destroys an indexed document
    Then the payload is borrowed and all index allocations are returned to the resource

  @B11
  Scenario: Budgets
    Given a depth budget of one
    When the consumer reads llee
    Then it reports depth_limit_exceeded

  @B12
  Scenario: Read-only traversal
    Given two binary keys starting with 0x7f and 0x80
    When the reader advances a copied iterator
    Then the original iterator still observes the first key and the copy observes the second

  @B13
  Scenario: Canonical output
    Given a record declares name before length
    When the serializer drains one byte at a time
    Then the output equals complete serialization with length before name

  @B14
  Scenario: Fixed output
    Given a destination that is too small
    When the caller requests a complete encode
    Then the call fails and leaves the destination unchanged

  @B15
  Scenario: Application ownership
    Given a described file record
    When the application projects an indexed value and parses the same bytes directly
    Then both routes deliver the same application fields

  @B16
  Scenario: Conversion errors
    Given the integer i-42e and the string 3:-42
    When both are converted to unsigned integers
    Then the first reports integer_overflow and the second reports type_mismatch

  @B17
  Scenario: Optional Codecs integration
    Given a record with a large binary field
    When the user invokes both complete writers
    Then the byte sequences are identical

  @B18
  Scenario: Evidence identity
    Given a known target with a required result missing
    When the matrix is summarized
    Then the lane stays unverified

  @B19
  Scenario: Nested application records
    Given a described record containing a nested record with a sequence of files
    When the consumer decodes the canonical bytes directly, in fragments and from an indexed view
    Then the three results agree and both complete writers reproduce the original bytes

  @B20
  Scenario: Field names
    Given a member named piece_length mapped to the key piece length
    When the application reads and writes its containing record
    Then the adapter requires the spaced key and emits it in canonical position

  @B21
  Scenario: Dynamic maps
    Given a map with empty, embedded-zero and high-octet keys
    When the application serializes it and reads it back
    Then the dictionary has strictly increasing byte keys and the decoded map preserves all key and value bytes
